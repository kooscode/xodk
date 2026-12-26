// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Reading FATX volumes (src/console/memory_units/fatx_volume.cpp) on the build machine: volumes laid out as
// src/console/storage/format_volume.cpp formats them are built in memory, sector by sector, with folders, files in
// clusters that follow each other and in scattered ones, deleted entries, and both cluster table widths (16-bit for a
// memory unit's 8 MB, 32-bit for a large volume); the reader must list and read them back exactly, find names whatever
// their case, and refuse what is not a FATX volume, a file larger than allowed, and a missing path. Each check prints
// "memory_units_host: PASS name" or "memory_units_host: FAIL name" with what it got; the exit status is the number of
// failures.

#include "console/memory_units/fatx_volume.h"
#include "console/storage/fatx.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

using namespace xodk::console;
using namespace xodk::console::memory_units;

namespace {

int failures = 0;

void Check(const std::string &name, bool passed, const std::string &detail = "")
{
    std::printf("memory_units_host: %s %s%s%s\n", passed ? "PASS" : "FAIL", name.c_str(), detail.empty() ? "" : ": ", detail.c_str());
    failures += passed ? 0 : 1;
}

// --- A volume in memory

// A device of sectorCount sectors, stored sparsely: sectors never written read as zeros.
struct Device {
    uint32_t sectorCount;
    std::map<uint32_t, std::vector<uint8_t>> sectors;
    uint32_t reads = 0;                      // sector reads asked for
    uint32_t failingSector = UINT32_MAX;     // a read that covers this sector fails

    void Write(uint64_t offset, const void *data, size_t size)
    {
        auto *bytes = static_cast<const uint8_t *>(data);
        for (size_t done = 0; done < size; done++) {
            uint64_t at = offset + done;
            std::vector<uint8_t> &sector = sectors[static_cast<uint32_t>(at / SECTOR_BYTES)];
            sector.resize(SECTOR_BYTES);
            sector[at % SECTOR_BYTES] = bytes[done];
        }
    }
};

bool ReadDevice(void *context, uint32_t firstSector, uint32_t sectorCount, void *buffer)
{
    auto *device = static_cast<Device *>(context);
    if (firstSector >= device->sectorCount || sectorCount > device->sectorCount - firstSector)
        return false;
    if (device->failingSector >= firstSector && device->failingSector - firstSector < sectorCount)
        return false;
    auto *out = static_cast<uint8_t *>(buffer);
    for (uint32_t index = 0; index < sectorCount; index++) {
        auto found = device->sectors.find(firstSector + index);
        if (found == device->sectors.end())
            memset(out + index * SECTOR_BYTES, 0, SECTOR_BYTES);
        else
            memcpy(out + index * SECTOR_BYTES, found->second.data(), SECTOR_BYTES);
    }
    device->reads += sectorCount;
    return true;
}

// Builds a FATX volume over a device as the formatter lays it out, and puts folders and files on it.
class VolumeBuilder {
public:
    // headerSectorBytes: the sector the superblock counts clusters in: 4 KiB as the console formats a memory unit, 512
    // bytes as other formatters do.
    VolumeBuilder(Device *target, uint32_t clusterBytes, uint32_t headerSectorBytes = 4096) : device(target), clusterSize(clusterBytes)
    {
        uint64_t deviceBytes = static_cast<uint64_t>(device->sectorCount) * SECTOR_BYTES;
        clusterCount = static_cast<uint32_t>(deviceBytes / clusterSize) + 1;
        wide = clusterCount >= storage::FATX32_FIRST_CLUSTER_COUNT;
        uint64_t tableBytes = static_cast<uint64_t>(clusterCount) * (wide ? 4 : 2);
        tableBytes = (tableBytes + 4095) & ~uint64_t{4095};
        dataStart = 4096 + tableBytes;
        std::vector<uint8_t> superblock(4096, 0xFF);
        storage::FatxSuperblock header{storage::FATX_SIGNATURE, 0x12345678, clusterSize / headerSectorBytes, 1, 0};
        memcpy(superblock.data(), &header, sizeof(header));
        device->Write(0, superblock.data(), superblock.size());
        SetEntry(0, 0xFFFFFFF8);
        SetEntry(1, 0xFFFFFFFF);
        EmptyFolder(1);
    }

    // A folder entry in the folder at folderCluster; returns the new entry's first cluster (a new empty folder for
    // isFolder). clusters gives the file's clusters in order (allocated from nextCluster when empty).
    uint32_t Add(uint32_t folderCluster, const std::string &name, bool isFolder, const std::vector<uint8_t> &data,
                 std::vector<uint32_t> clusters = {}, uint8_t nameLength = 0)
    {
        size_t needed = isFolder ? 1 : (data.size() + clusterSize - 1) / clusterSize;
        if (clusters.empty()) {
            for (size_t index = 0; index < needed; index++)
                clusters.push_back(nextCluster++);
        }
        for (size_t index = 0; index < clusters.size(); index++)
            SetEntry(clusters[index], index + 1 < clusters.size() ? clusters[index + 1] : 0xFFFFFFFF);
        if (isFolder) {
            EmptyFolder(clusters[0]);
        } else {
            for (size_t index = 0; index < clusters.size(); index++) {
                size_t start = index * clusterSize;
                size_t length = std::min<size_t>(clusterSize, data.size() - start);
                device->Write(ClusterOffset(clusters[index]), data.data() + start, length);
            }
        }
        uint8_t entry[64];
        memset(entry, 0, sizeof(entry));
        entry[0] = nameLength != 0 ? nameLength : static_cast<uint8_t>(name.size());
        entry[1] = isFolder ? 0x10 : 0x00;
        memcpy(entry + 2, name.data(), name.size());
        uint32_t first = clusters.empty() ? 0 : clusters[0];
        uint32_t size = isFolder ? 0 : static_cast<uint32_t>(data.size());
        memcpy(entry + 44, &first, 4);
        memcpy(entry + 48, &size, 4);
        uint16_t date = static_cast<uint16_t>(((2026 - 2000) << 9) | (12 << 5) | 13);  // 2026-12-13
        uint16_t time = static_cast<uint16_t>((10 << 11) | (30 << 5) | 5);              // 10:30:10
        memcpy(entry + 52, &time, 2);
        memcpy(entry + 54, &date, 2);
        uint32_t &used = usedEntries[folderCluster];
        device->Write(ClusterOffset(folderCluster) + used * 64, entry, sizeof(entry));
        used++;
        return first;
    }

    // Raw bytes in the folder at folderCluster where its next entries go, a whole number of 64-byte slots: what an
    // earlier use of the device left there.
    void Leave(uint32_t folderCluster, const std::vector<uint8_t> &bytes)
    {
        uint32_t &used = usedEntries[folderCluster];
        device->Write(ClusterOffset(folderCluster) + used * 64, bytes.data(), bytes.size());
        used += static_cast<uint32_t>(bytes.size() / 64);
    }

    // Sets the cluster table's entry for cluster: the next cluster of its chain, or an end value.
    void Link(uint32_t cluster, uint32_t next)
    {
        SetEntry(cluster, next);
    }

    // The cluster table's first sector: the superblock takes the first 4 KiB.
    static constexpr uint32_t TABLE_SECTOR = 4096 / SECTOR_BYTES;

    uint32_t nextCluster = 2;  // the next cluster Add allocates

private:
    uint64_t ClusterOffset(uint32_t cluster) const
    {
        return dataStart + static_cast<uint64_t>(cluster - 1) * clusterSize;
    }

    void SetEntry(uint32_t cluster, uint32_t value)
    {
        if (wide) {
            device->Write(4096 + uint64_t{cluster} * 4, &value, 4);
            return;
        }
        auto narrow = static_cast<uint16_t>(value);
        device->Write(4096 + uint64_t{cluster} * 2, &narrow, 2);
    }

    void EmptyFolder(uint32_t cluster)
    {
        std::vector<uint8_t> empty(clusterSize, 0xFF);
        device->Write(ClusterOffset(cluster), empty.data(), empty.size());
    }

    Device *device;
    uint32_t clusterSize;
    uint32_t clusterCount;
    bool wide;
    uint64_t dataStart;
    std::map<uint32_t, uint32_t> usedEntries;  // entries written so far per folder cluster
};

std::vector<uint8_t> Pattern(size_t size, uint8_t seed)
{
    std::vector<uint8_t> data(size);
    for (size_t index = 0; index < size; index++)
        data[index] = static_cast<uint8_t>(seed + index * 7 + (index >> 9));
    return data;
}

std::string Names(const std::vector<storage::DirectoryEntry> &entries)
{
    std::string names;
    for (const storage::DirectoryEntry &entry : entries)
        names += (names.empty() ? "" : ",") + entry.name + (entry.isDirectory ? "/" : "");
    return names;
}

// --- The checks

// A memory unit's 8 MB with 16 KB clusters: a 16-bit cluster table.
void CheckMemoryUnitVolume()
{
    Device device{8 * 1024 * 1024 / SECTOR_BYTES, {}};
    VolumeBuilder builder(&device, 16384);
    std::vector<uint8_t> bios256 = Pattern(256 * 1024, 3);
    std::vector<uint8_t> bios1m = Pattern(1024 * 1024, 9);
    std::vector<uint8_t> small = Pattern(1000, 5);
    uint32_t omos = builder.Add(1, "OMOS", true, {});
    uint32_t bios = builder.Add(omos, "BIOS", true, {});
    builder.Add(bios, "red.bin", false, bios256);
    // Scattered clusters, out of order: 70, 90, 80, ... (64 clusters for 1 MB).
    std::vector<uint32_t> scattered;
    for (uint32_t index = 0; index < 64; index++)
        scattered.push_back(index % 2 == 0 ? 200 + index : 400 - index);
    builder.Add(bios, "Big 1M.BIN", false, bios1m, scattered);
    builder.Add(1, "gone.bin", false, small, {}, 0xE5);
    builder.Add(1, "notes.txt", false, small);

    FATXVolume volume;
    Check("an 8 MB unit opens", volume.Open(ReadDevice, &device, device.sectorCount));
    std::vector<storage::DirectoryEntry> entries;
    storage::ListResult listed = volume.ListDirectory("\\", &entries);
    Check("the top folder lists without deleted entries", listed == storage::ListResult::SUCCESS && Names(entries) == "OMOS/,notes.txt", Names(entries));
    listed = volume.ListDirectory("/omos/bios/", &entries);
    Check("a nested folder lists, any case and separator", listed == storage::ListResult::SUCCESS && Names(entries) == "red.bin,Big 1M.BIN",
          Names(entries));
    bool sizes = entries.size() == 2 && entries[0].size == bios256.size() && entries[1].size == bios1m.size() && !entries[0].isDirectory;
    Check("file sizes", sizes);
    // 2026-12-13 10:30:10 UTC.
    Check("modified time", !entries.empty() && entries[0].lastWriteTime == 1797157810, entries.empty() ? "" : std::to_string(entries[0].lastWriteTime));

    std::vector<uint8_t> contents;
    ReadFileResult read = volume.ReadFile("\\OMOS\\BIOS\\red.bin", 1024 * 1024, &contents);
    Check("a file in clusters that follow each other reads back", read == ReadFileResult::SUCCESS && contents == bios256);
    read = volume.ReadFile("\\omos\\bios\\big 1m.bin", 1024 * 1024, &contents);
    Check("a file in scattered clusters reads back", read == ReadFileResult::SUCCESS && contents == bios1m);
    read = volume.ReadFile("\\notes.txt", 1024, &contents);
    Check("a file smaller than a cluster reads back", read == ReadFileResult::SUCCESS && contents == small);
    read = volume.ReadFile("\\OMOS\\BIOS\\Big 1M.BIN", 512 * 1024, &contents);
    Check("a file above the limit is refused", read == ReadFileResult::TOO_LARGE && contents.empty());
    read = volume.ReadFile("\\gone.bin", 1024, &contents);
    Check("a deleted file is not found", read == ReadFileResult::NOT_FOUND);
    read = volume.ReadFile("\\OMOS", 1024, &contents);
    Check("a folder is not read as a file", read == ReadFileResult::IS_A_FOLDER);
    Check("a missing folder", volume.ListDirectory("\\nothing", &entries) == storage::ListResult::NOT_FOUND && entries.empty());
    Check("a file is not listed as a folder", volume.ListDirectory("\\notes.txt", &entries) == storage::ListResult::NOT_A_FOLDER);
    Check("a path through a file", volume.ReadFile("\\notes.txt\\x", 1024, &contents) == ReadFileResult::NOT_FOUND);
}

// A large volume: a 32-bit cluster table.
void CheckWideTable()
{
    Device device{static_cast<uint32_t>(2ull * 1024 * 1024 * 1024 / SECTOR_BYTES), {}};
    VolumeBuilder builder(&device, 16384);
    std::vector<uint8_t> data = Pattern(100000, 11);
    // A file whose chain crosses from one cluster table sector into another, far into the volume.
    builder.Add(1, "far.bin", false, data, {70000, 70001, 70002, 1000, 1001, 90000, 90001});
    FATXVolume volume;
    Check("a 2 GB volume opens", volume.Open(ReadDevice, &device, device.sectorCount));
    std::vector<uint8_t> contents;
    ReadFileResult read = volume.ReadFile("\\far.bin", 1024 * 1024, &contents);
    Check("a 32-bit cluster table chain reads back", read == ReadFileResult::SUCCESS && contents == data);
}

// A folder whose entries hold bytes no FATX name has (a cluster that is not a folder) fails to list, not shown as names.
void CheckDamagedFolder()
{
    Device device{8 * 1024 * 1024 / SECTOR_BYTES, {}};
    VolumeBuilder builder(&device, 16384);
    builder.Add(1, "good.bin", false, Pattern(100, 1));
    builder.Add(1, std::string("F\x01;i\xB0" "fX"), false, Pattern(100, 2));
    FATXVolume volume;
    std::vector<storage::DirectoryEntry> entries;
    Check("a damaged folder opens", volume.Open(ReadDevice, &device, device.sectorCount));
    Check("a slot with a name no FATX name has is skipped", volume.ListDirectory("\\", &entries) == storage::ListResult::SUCCESS
          && Names(entries) == "good.bin", Names(entries));
    Check("and counted", volume.SkippedEntries() == 1, std::to_string(volume.SkippedEntries()));
}

// A unit the console formatted over a device that held another file system: the top folder's cluster still holds that
// file system's bytes (33 slots of a 16-bit table), and the console put its entries after them. A 960 MiB device: a
// 16-bit table, the top folder at sector 256.
void CheckLeftoverSlots()
{
    Device device{1006632960 / SECTOR_BYTES, {}};
    VolumeBuilder builder(&device, 16384);
    std::vector<uint8_t> leftover(33 * 64);
    for (size_t index = 0; index < leftover.size(); index += 2) {
        auto value = static_cast<uint16_t>(0x0801 + index / 2);
        memcpy(leftover.data() + index, &value, 2);
    }
    builder.Leave(1, leftover);
    std::vector<uint8_t> first = Pattern(256 * 1024, 5);
    builder.Add(1, "first.bin", false, first);
    builder.Add(1, "second.bin", false, Pattern(256 * 1024, 6));
    builder.Add(1, "empty.txt", false, {});
    FATXVolume volume;
    std::vector<storage::DirectoryEntry> entries;
    std::vector<uint8_t> contents;
    Check("a unit with leftover slots opens", volume.Open(ReadDevice, &device, device.sectorCount));
    Check("at the console's layout, without looking", volume.Note().empty() && volume.GetLayout().dataSector == 256 && !volume.GetLayout().wideTable,
          volume.Note() + " data at " + std::to_string(volume.GetLayout().dataSector));
    Check("its entries list", volume.ListDirectory("\\", &entries) == storage::ListResult::SUCCESS && Names(entries) == "first.bin,second.bin,empty.txt",
          Names(entries));
    Check("the leftover slots are skipped", volume.SkippedEntries() == 33, std::to_string(volume.SkippedEntries()));
    Check("a file reads back", volume.ReadFile("\\first.bin", 1 << 20, &contents) == ReadFileResult::SUCCESS && contents == first);
    Check("an empty file reads as empty", volume.ReadFile("\\empty.txt", 1 << 20, &contents) == ReadFileResult::SUCCESS && contents.empty());
}

// A folder whose slots mix leftover bytes, a deleted entry and an end-of-folder marker: leftover slots are skipped and
// never end the folder, a deleted entry is not listed, and nothing after the end marker is, whatever it holds.
void CheckFolderMarkers()
{
    for (uint8_t endMarker : {uint8_t{0x00}, uint8_t{0xFF}}) {
        Device device{1006632960 / SECTOR_BYTES, {}};
        VolumeBuilder builder(&device, 16384);
        std::vector<uint8_t> leftover(4 * 64);
        for (size_t index = 0; index < leftover.size(); index += 2) {
            auto value = static_cast<uint16_t>(0x0801 + index / 2);
            memcpy(leftover.data() + index, &value, 2);
        }
        builder.Leave(1, leftover);
        builder.Add(1, "gone.bin", false, Pattern(1000, 1), {}, 0xE5);
        std::vector<uint8_t> kept = Pattern(20000, 2);
        builder.Add(1, "kept.bin", false, kept);
        std::vector<uint8_t> end(64, 0);
        end[0] = endMarker;
        builder.Leave(1, end);
        builder.Add(1, "after.bin", false, Pattern(1000, 3));
        FATXVolume volume;
        std::vector<storage::DirectoryEntry> entries;
        std::vector<uint8_t> contents;
        std::string marker = endMarker == 0 ? " (end marker 0x00)" : " (end marker 0xFF)";
        Check("a folder with mixed slots opens" + marker, volume.Open(ReadDevice, &device, device.sectorCount), volume.Problem());
        Check("only the live entry before the end marker lists" + marker,
              volume.ListDirectory("\\", &entries) == storage::ListResult::SUCCESS && Names(entries) == "kept.bin", Names(entries));
        Check("the leftover slots are skipped, the deleted one is not counted" + marker, volume.SkippedEntries() == 4,
              std::to_string(volume.SkippedEntries()));
        Check("the deleted entry does not read" + marker, volume.ReadFile("\\gone.bin", 1 << 20, &contents) != ReadFileResult::SUCCESS);
        Check("an entry after the end marker does not read" + marker, volume.ReadFile("\\after.bin", 1 << 20, &contents) != ReadFileResult::SUCCESS);
        Check("the live entry reads back" + marker, volume.ReadFile("\\kept.bin", 1 << 20, &contents) == ReadFileResult::SUCCESS && contents == kept);
    }
}

// A volume another formatter laid out for less than the whole device (a unit built from a larger flash chip): the top
// folder is not where the usual layout for the device's size puts it, and is found by looking for it.
void CheckOtherFormatter()
{
    constexpr uint32_t VOLUME_SECTORS = 1024 * 1024 * 1024 / SECTOR_BYTES;  // formatted as 1 GB, 2 KB clusters: a 32-bit table
    Device device{VOLUME_SECTORS, {}};
    VolumeBuilder builder(&device, 2048, 512);
    uint32_t folder = builder.Add(1, "OMOS", true, {});
    std::vector<uint8_t> bios = Pattern(256 * 1024, 4);
    builder.Add(folder, "chip.bin", false, bios);
    device.sectorCount = VOLUME_SECTORS * 4;  // the unit reports 4 GB
    FATXVolume volume;
    Check("a 1 GB volume on a 4 GB unit opens", volume.Open(ReadDevice, &device, device.sectorCount));
    Check("its layout was found by search", volume.Note().starts_with("FATX layout found by search: data at sector 4112"), volume.Note());
    Check("and says so", volume.GetLayout().foundBySearch);
    std::vector<storage::DirectoryEntry> entries;
    std::vector<uint8_t> contents;
    Check("its top folder lists", volume.ListDirectory("\\", &entries) == storage::ListResult::SUCCESS && Names(entries) == "OMOS/", Names(entries));
    Check("its file reads back", volume.ReadFile("\\OMOS\\chip.bin", 1 << 20, &contents) == ReadFileResult::SUCCESS && contents == bios);
    FATXVolume again;
    uint32_t reads = device.reads;
    FATXVolume::Layout layout = volume.GetLayout();
    Check("a known layout opens without looking", again.Open(ReadDevice, &device, device.sectorCount, &layout) && device.reads - reads <= 1,
          std::to_string(device.reads - reads) + " sector reads");
    Check("and keeps its note", again.GetLayout().foundBySearch && again.Note() == volume.Note());
}

// A superblock that counts 512-byte sectors (32 for 16 KB clusters), as other formatters write it: the volume opens
// with that count, without looking.
void CheckFiveTwelveByteSectors()
{
    Device device{64 * 1024 * 1024 / SECTOR_BYTES, {}};
    VolumeBuilder builder(&device, 16384, 512);
    uint32_t folder = builder.Add(1, "OMOS", true, {});
    std::vector<uint8_t> bios = Pattern(256 * 1024, 6);
    builder.Add(folder, "chip.bin", false, bios);
    FATXVolume volume;
    std::vector<uint8_t> contents;
    Check("a superblock counting 512-byte sectors opens", volume.Open(ReadDevice, &device, device.sectorCount), volume.Problem());
    Check("without looking", volume.Note().empty(), volume.Note());
    Check("its file reads back", volume.ReadFile("\\OMOS\\chip.bin", 1 << 20, &contents) == ReadFileResult::SUCCESS && contents == bios);
}

// A unit as the console formats it, 4 GB as one reported: 4 in the superblock, 16 KB clusters, data at sector 1928.
void CheckConsoleUnit()
{
    Device device{7848032, {}};  // 4,018,192,384 bytes
    VolumeBuilder builder(&device, 16384);
    builder.Add(1, "bios.bin", false, Pattern(1000, 8));
    FATXVolume volume;
    std::vector<storage::DirectoryEntry> entries;
    Check("a 4 GB unit as the console formats it opens", volume.Open(ReadDevice, &device, device.sectorCount), volume.Problem());
    Check("without looking", volume.Note().empty(), volume.Note());
    Check("and was not found by search", !volume.GetLayout().foundBySearch);
    Check("at the console's layout", volume.GetLayout().dataSector == 1928 && volume.GetLayout().sectorsPerCluster == 32 && volume.GetLayout().wideTable,
          std::to_string(volume.GetLayout().dataSector));
    Check("its top folder lists", volume.ListDirectory("\\", &entries) == storage::ListResult::SUCCESS && Names(entries) == "bios.bin", Names(entries));
}

// An 8 MB unit as the console formats it whose only file was deleted: the top folder's first slot is a deleted entry and
// the rest is 0xFF. The volume opens at the console's layout and lists as empty, not as unformatted.
void CheckDeletedOnlyEntry()
{
    Device device{8 * 1024 * 1024 / SECTOR_BYTES, {}};
    VolumeBuilder builder(&device, 16384);
    builder.Add(1, "save.bin", false, Pattern(1000, 7), {}, 0xE5);
    FATXVolume volume;
    std::vector<storage::DirectoryEntry> entries;
    Check("a unit whose only entry is deleted opens", volume.Open(ReadDevice, &device, device.sectorCount), volume.Problem());
    Check("at the console's layout", volume.Note().empty() && volume.GetLayout().dataSector == 16, volume.Note());
    Check("and lists as empty", volume.ListDirectory("\\", &entries) == storage::ListResult::SUCCESS && entries.empty(), Names(entries));
}

// A folder whose cluster chain loops back on itself, its cluster full of entries: the listing fails once the chain
// returns to a cluster it has read, instead of repeating the cluster's entries.
void CheckLoopingFolder()
{
    Device device{8 * 1024 * 1024 / SECTOR_BYTES, {}};
    VolumeBuilder builder(&device, 16384);
    for (int index = 0; index < 256; index++)
        builder.Add(1, "f" + std::to_string(index), false, {});
    builder.Link(1, 1);
    FATXVolume volume;
    std::vector<storage::DirectoryEntry> entries;
    Check("a unit with a looping top folder opens", volume.Open(ReadDevice, &device, device.sectorCount), volume.Problem());
    uint32_t reads = device.reads;
    storage::ListResult listed = volume.ListDirectory("\\", &entries);
    Check("its listing fails", listed == storage::ListResult::FAILED && entries.empty(), std::to_string(entries.size()) + " entries");
    Check("after reading the cluster once", device.reads - reads <= 2 * 32 + 1, std::to_string(device.reads - reads) + " sector reads");
    Check("and says why", volume.Problem().find("loops") != std::string::npos, volume.Problem());
}

// A folder of two clusters (257 entries) whose cluster table sector cannot be read: the listing fails, instead of
// returning the first cluster's 256 entries as the whole folder.
void CheckUnreadableTable()
{
    Device device{8 * 1024 * 1024 / SECTOR_BYTES, {}};
    VolumeBuilder builder(&device, 16384);
    builder.nextCluster = 3;  // cluster 2 holds the top folder's second part
    builder.Link(1, 2);
    builder.Link(2, 0xFFFFFFFF);
    for (int index = 0; index < 257; index++)
        builder.Add(1, "f" + std::to_string(index), false, {});
    FATXVolume volume;
    std::vector<storage::DirectoryEntry> entries;
    std::vector<uint8_t> contents;
    Check("a unit with a two-cluster top folder opens", volume.Open(ReadDevice, &device, device.sectorCount), volume.Problem());
    Check("all 257 entries list", volume.ListDirectory("\\", &entries) == storage::ListResult::SUCCESS && entries.size() == 257,
          std::to_string(entries.size()) + " entries");
    device.failingSector = VolumeBuilder::TABLE_SECTOR;
    FATXVolume failing;
    Check("it opens again", failing.Open(ReadDevice, &device, device.sectorCount), failing.Problem());
    storage::ListResult listed = failing.ListDirectory("\\", &entries);
    Check("with the table unreadable, the listing fails", listed == storage::ListResult::FAILED && entries.empty(),
          std::to_string(entries.size()) + " entries");
    Check("and says why", failing.Problem().find("cluster table") != std::string::npos, failing.Problem());
    Check("a file in the folder's second part is not found by mistake",
          failing.ReadFile("\\f300", 1024, &contents) == ReadFileResult::FAILED, "");
}

// A file above the limit gives its size, so a caller can size a buffer.
void CheckTooLargeGivesSize()
{
    Device device{8 * 1024 * 1024 / SECTOR_BYTES, {}};
    VolumeBuilder builder(&device, 16384);
    builder.Add(1, "big.bin", false, Pattern(40000, 2));
    FATXVolume volume;
    std::vector<uint8_t> contents;
    size_t fileSize = 0;
    Check("a volume with a 40000-byte file opens", volume.Open(ReadDevice, &device, device.sectorCount));
    Check("a read with a smaller limit gives TOO_LARGE and the size",
          volume.ReadFile("\\big.bin", 1000, &contents, &fileSize) == ReadFileResult::TOO_LARGE && fileSize == 40000 && contents.empty(),
          std::to_string(fileSize));
    Check("a read that fits gives the size too", volume.ReadFile("\\big.bin", 40000, &contents, &fileSize) == ReadFileResult::SUCCESS
          && fileSize == 40000 && contents.size() == 40000, std::to_string(fileSize));
}

void CheckNotFATX()
{
    Device device{16384, {}};
    std::vector<uint8_t> junk = Pattern(4096, 1);
    device.Write(0, junk.data(), junk.size());
    FATXVolume volume;
    Check("a device without FATX is refused", !volume.Open(ReadDevice, &device, device.sectorCount));
    Device tiny{8, {}};
    VolumeBuilder builder(&tiny, 16384);
    Check("a superblock whose layout does not fit is refused", !volume.Open(ReadDevice, &tiny, tiny.sectorCount));
}

}  // namespace

int main()
{
    CheckMemoryUnitVolume();
    CheckWideTable();
    CheckDamagedFolder();
    CheckLeftoverSlots();
    CheckFolderMarkers();
    CheckOtherFormatter();
    CheckFiveTwelveByteSectors();
    CheckConsoleUnit();
    CheckDeletedOnlyEntry();
    CheckLoopingFolder();
    CheckUnreadableTable();
    CheckTooLargeGivesSize();
    CheckNotFATX();
    std::printf("memory_units_host: done, %d failed\n", failures);
    return failures;
}
