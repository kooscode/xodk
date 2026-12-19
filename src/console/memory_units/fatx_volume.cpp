// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Reading a FATX volume through its sectors (https://xboxdevwiki.net/FATX), laid out as console/storage/format_volume.cpp
// writes one: a 4 KiB superblock, then the cluster table (one entry per cluster plus one, 16-bit below 65520 clusters,
// 32-bit above, rounded up to 4 KiB), then the clusters, numbered from 1; the top folder starts at the cluster the
// superblock names. A folder is a chain of clusters of 64-byte entries.

#include "console/memory_units/fatx_volume.h"

#include "console/storage/fatx.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <strings.h>
#include <utility>

namespace xodk::console::memory_units {

namespace {

constexpr uint32_t SUPERBLOCK_BYTES = 4096;
constexpr uint32_t TABLE_ALIGNMENT = 4096;
// A memory unit's sector as FATX counts it, in 512-byte sectors (4 KiB).
constexpr uint32_t UNIT_SECTOR_SECTORS = 8;
// The longest folder chain followed, in clusters: a longer one is taken as a damaged table and fails the listing.
constexpr uint32_t MAX_FOLDER_CLUSTERS = 4096;
// How much of the top folder is read to tell whether a layout puts it in the right place: 16 KiB, a memory unit's cluster.
constexpr uint32_t TOP_CHECK_SECTORS = 32;

// A folder entry as a cluster stores it.
struct [[gnu::packed]] FATXDirectoryEntry {
    uint8_t nameLength;  // also marks the end of the folder (0x00, 0xFF) and deleted entries (0xE5)
    uint8_t attributes;
    char name[42];
    uint32_t firstCluster;
    uint32_t size;
    uint16_t modifiedTime;  // FAT time and date, the year counted from 2000
    uint16_t modifiedDate;
    uint16_t createdTime;
    uint16_t createdDate;
    uint16_t accessedTime;
    uint16_t accessedDate;
};

static_assert(sizeof(FATXDirectoryEntry) == 64);

constexpr uint8_t END_OF_FOLDER = 0x00;
constexpr uint8_t END_OF_FOLDER_ERASED = 0xFF;
constexpr uint8_t DELETED_ENTRY = 0xE5;
constexpr uint8_t ATTRIBUTE_READ_ONLY = 0x01;
constexpr uint8_t ATTRIBUTE_HIDDEN = 0x02;
constexpr uint8_t ATTRIBUTE_DIRECTORY = 0x10;
constexpr size_t MAX_NAME_LENGTH = 42;

// FATX names hold printable ASCII other than "*/:<>?\| (https://xboxdevwiki.net/FATX). A name with any other byte
// means the folder's cluster does not hold a folder (a wrong cluster, or data that never arrived), and its listing fails
// instead of showing it.
bool IsValidName(const char *name, size_t length)
{
    for (size_t index = 0; index < length; index++) {
        auto character = static_cast<unsigned char>(name[index]);
        if (character < 0x20 || character > 0x7E || std::string_view("\"*/:<>?\\|").find(static_cast<char>(character)) != std::string_view::npos)
            return false;
    }
    return length > 0;
}

constexpr uint8_t KNOWN_ATTRIBUTES = 0x37;  // read-only, hidden, system, label, directory, archive

// Whether the first entry in sector is a live FATX entry.
bool IsEntry(const FATXDirectoryEntry &stored)
{
    return stored.nameLength != END_OF_FOLDER && stored.nameLength != END_OF_FOLDER_ERASED && stored.nameLength != DELETED_ENTRY
           && stored.nameLength <= MAX_NAME_LENGTH && IsValidName(stored.name, stored.nameLength) && (stored.attributes & ~KNOWN_ATTRIBUTES) == 0
           && (stored.firstCluster != 0 || (stored.size == 0 && (stored.attributes & ATTRIBUTE_DIRECTORY) == 0));  // an empty file has no cluster
}

// Whether sector starts a folder: up to its end marker, every entry is a FATX entry (a name of FATX text, known
// attributes) or a deleted one, and at least one is live.
bool StartsFolder(const uint8_t *sector)
{
    int live = 0;
    for (size_t offset = 0; offset + sizeof(FATXDirectoryEntry) <= SECTOR_BYTES; offset += sizeof(FATXDirectoryEntry)) {
        FATXDirectoryEntry stored;
        memcpy(&stored, sector + offset, sizeof(stored));
        if (stored.nameLength == END_OF_FOLDER || stored.nameLength == END_OF_FOLDER_ERASED)
            break;
        if (stored.nameLength == DELETED_ENTRY)
            continue;
        if (!IsEntry(stored))
            return false;
        live++;
    }
    return live > 0;
}

// Whether a folder's first bytes hold no live entry: only deleted entries, if any, before its end marker or the end of
// what was read. An empty volume's top folder, or one whose files were all deleted.
bool LooksEmpty(const std::vector<uint8_t> &folder)
{
    for (size_t offset = 0; offset + sizeof(FATXDirectoryEntry) <= folder.size(); offset += sizeof(FATXDirectoryEntry)) {
        uint8_t nameLength = folder[offset];
        if (nameLength == END_OF_FOLDER || nameLength == END_OF_FOLDER_ERASED)
            return true;
        if (nameLength != DELETED_ENTRY)
            return false;
    }
    return true;
}

// Days from 1970-01-01 to the given date of the proleptic Gregorian calendar.
int64_t DaysSince1970(int year, unsigned month, unsigned day)
{
    year -= month <= 2 ? 1 : 0;
    int64_t era = (year >= 0 ? year : year - 399) / 400;
    unsigned yearOfEra = static_cast<unsigned>(year - era * 400);
    unsigned dayOfYear = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    unsigned dayOfEra = yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear;
    return era * 146097 + static_cast<int64_t>(dayOfEra) - 719468;
}

// A FAT date and time as seconds since 1970 (UTC); 0 when the date is not set or not valid.
int64_t SecondsOf(uint16_t date, uint16_t time)
{
    unsigned day = date & 0x1F;
    unsigned month = (date >> 5) & 0x0F;
    int year = 2000 + (date >> 9);
    if (date == 0 || day == 0 || month == 0 || month > 12)
        return 0;
    int64_t seconds = DaysSince1970(year, month, day) * 86400;
    return seconds + (time >> 11) * 3600 + ((time >> 5) & 0x3F) * 60 + (time & 0x1F) * 2;
}

// The next part of path from position on, after any separators; empty at the end.
std::string_view NextPart(const char *path, size_t *position)
{
    while (path[*position] == '\\' || path[*position] == '/')
        (*position)++;
    size_t start = *position;
    while (path[*position] != '\0' && path[*position] != '\\' && path[*position] != '/')
        (*position)++;
    return std::string_view(path + start, *position - start);
}

}  // namespace

// --- Problems

void FATXVolume::Describe(const char *format, ...)
{
    char text[256];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    problem = text;
}

// --- Opening

bool FATXVolume::Open(SectorReader sectorReader, void *readerContext, uint32_t deviceSectors, const Layout *known)
{
    reader = sectorReader;
    context = readerContext;
    cachedSector = UINT32_MAX;
    problem.clear();
    std::vector<uint8_t> sector(SECTOR_BYTES);
    if (deviceSectors == 0 || !reader(context, 0, 1, sector.data()))
        return false;
    storage::FatxSuperblock superblock;
    memcpy(&superblock, sector.data(), sizeof(superblock));
    if (superblock.signature != storage::FATX_SIGNATURE || superblock.sectorsPerCluster == 0 || superblock.sectorsPerCluster > 1024) {
        Describe("no FATX superblock (signature %08lx, %lu sectors a cluster)", static_cast<unsigned long>(superblock.signature),
                 static_cast<unsigned long>(superblock.sectorsPerCluster));
        return false;
    }
    sectorsPerCluster = superblock.sectorsPerCluster;
    rootCluster = superblock.rootDirectoryCluster;
    note.clear();
    foundBySearch = false;
    if (known != nullptr && known->sectorsPerCluster != 0) {
        // The layout an earlier Open found for this device.
        sectorsPerCluster = known->sectorsPerCluster;
        dataSector = known->dataSector;
        clusterCount = known->clusterCount;
        wideTable = known->wideTable;
        tableSector = SUPERBLOCK_BYTES / SECTOR_BYTES;
        note = known->note;
        foundBySearch = known->foundBySearch;
        return true;
    }
    // Memory units count a cluster in 4 KiB sectors: the console formats a unit with 4 in this field for 16 KiB
    // clusters (https://xboxdevwiki.net/FATX gives 4 as the usual value on memory units). Other formatters count
    // 512-byte sectors. The layout under each count, for the whole device, is tried in that order: the one whose top
    // folder starts with an entry is taken.
    uint32_t superblockSectors = sectorsPerCluster;
    tableSector = SUPERBLOCK_BYTES / SECTOR_BYTES;
    // The console's layout when its top folder looks empty: an empty volume, or a free part of a larger table.
    std::optional<Layout> emptyTop;
    bool fits = false;
    bool consoleLayout = true;
    for (uint32_t clusterSectors : {superblockSectors * UNIT_SECTOR_SECTORS, superblockSectors}) {
        if (!SetLayout(deviceSectors, clusterSectors))
            continue;
        fits = true;
        uint32_t topSectors = std::min(sectorsPerCluster, TOP_CHECK_SECTORS);
        std::vector<uint8_t> top(static_cast<size_t>(topSectors) * SECTOR_BYTES);
        if (!reader(context, dataSector + (rootCluster - 1) * sectorsPerCluster, topSectors, top.data()))
            return false;
        if (HoldsEntries(top))
            return true;
        if (consoleLayout) {
            consoleTopSector = dataSector + (rootCluster - 1) * sectorsPerCluster;
            consoleTopByte = top[0];
        }
        if (consoleLayout && LooksEmpty(top))
            emptyTop = GetLayout();
        consoleLayout = false;
    }
    if (!fits) {
        Describe("the FATX layout does not fit %lu sectors: %lu sectors a cluster, top folder at cluster %lu", static_cast<unsigned long>(deviceSectors),
                 static_cast<unsigned long>(superblockSectors), static_cast<unsigned long>(rootCluster));
        return false;
    }
    // Neither: a volume sized otherwise than for the whole device (a unit built from a larger flash chip, PC tools). The
    // top folder is looked for before the 512-byte count's data area, the furthest of the two; when it is found nowhere,
    // the console's layout stays if its top folder looked empty.
    if (!SetLayout(deviceSectors, superblockSectors))
        SetLayout(deviceSectors, superblockSectors * UNIT_SECTOR_SECTORS);
    if (FindLayout(deviceSectors))
        return true;
    if (!emptyTop)
        return false;
    sectorsPerCluster = emptyTop->sectorsPerCluster;
    dataSector = emptyTop->dataSector;
    clusterCount = emptyTop->clusterCount;
    wideTable = emptyTop->wideTable;
    note.clear();
    foundBySearch = false;
    problem.clear();
    return true;
}

// The layout the console's formatter writes over the whole device for clusters of clusterSectors 512-byte sectors:
// a table entry per cluster plus one, 16-bit below 65520 clusters, rounded up to 4 KiB after the superblock, then the
// clusters. False when the device cannot hold it.
bool FATXVolume::SetLayout(uint32_t deviceSectors, uint32_t clusterSectors)
{
    uint64_t deviceBytes = static_cast<uint64_t>(deviceSectors) * SECTOR_BYTES;
    uint64_t clusterBytes = static_cast<uint64_t>(clusterSectors) * SECTOR_BYTES;
    sectorsPerCluster = clusterSectors;
    clusterCount = static_cast<uint32_t>(deviceBytes / clusterBytes) + 1;
    wideTable = clusterCount >= storage::FATX32_FIRST_CLUSTER_COUNT;
    uint64_t tableBytes = static_cast<uint64_t>(clusterCount) * (wideTable ? 4 : 2);
    tableBytes = (tableBytes + TABLE_ALIGNMENT - 1) & ~static_cast<uint64_t>(TABLE_ALIGNMENT - 1);
    uint64_t data = tableSector + tableBytes / SECTOR_BYTES;
    dataSector = static_cast<uint32_t>(std::min<uint64_t>(data, UINT32_MAX));
    return data + clusterSectors <= deviceSectors && IsDataCluster(rootCluster);
}

// The top folder is looked for in the cluster table's area, at each 4 KiB boundary (where the table's rounding puts the
// data), from just after the table's first page up to where the computed layout put it: the first sector that holds
// FATX folder entries is taken as the top folder. The table's size then gives its width (a 16-bit table holds fewer
// than 65525 clusters, so at most 128 KiB) and its cluster count. The cluster size is checked against the first
// subfolder: the superblock's count of 4 KiB sectors, else the same count of 512-byte sectors.
bool FATXVolume::FindLayout(uint32_t deviceSectors)
{
    uint32_t computedData = dataSector;
    std::vector<uint8_t> sector(SECTOR_BYTES);
    constexpr uint32_t STEP = TABLE_ALIGNMENT / SECTOR_BYTES;
    uint32_t found = 0;
    for (uint32_t candidate = tableSector + STEP; candidate < computedData && found == 0; candidate += STEP) {
        if (!reader(context, candidate, 1, sector.data()))
            return false;
        if (StartsFolder(sector.data()))
            found = candidate;
    }
    if (found == 0) {
        Describe("the top folder (sector %lu) is not a FATX folder (first entry name length %u), and none is in the cluster table's area before "
                 "sector %lu; the superblock says %lu sectors a cluster", static_cast<unsigned long>(consoleTopSector), consoleTopByte,
                 static_cast<unsigned long>(computedData), static_cast<unsigned long>(sectorsPerCluster));
        return false;
    }
    uint64_t foundData = found - static_cast<uint64_t>(rootCluster - 1) * sectorsPerCluster;
    if (foundData <= tableSector || found < static_cast<uint64_t>(rootCluster - 1) * sectorsPerCluster) {
        Describe("a FATX folder at sector %lu does not fit the top folder's cluster %lu", static_cast<unsigned long>(found),
                 static_cast<unsigned long>(rootCluster));
        return false;
    }
    uint64_t tableBytes = (foundData - tableSector) * SECTOR_BYTES;
    wideTable = tableBytes > 2 * (storage::FATX32_FIRST_CLUSTER_COUNT - 1) + TABLE_ALIGNMENT;
    dataSector = static_cast<uint32_t>(foundData);
    uint32_t superblockSectors = sectorsPerCluster;
    sectorsPerCluster = PickClusterSize(found, superblockSectors);
    uint64_t byTable = tableBytes / (wideTable ? 4 : 2);
    uint64_t byDevice = (deviceSectors - static_cast<uint64_t>(dataSector)) / sectorsPerCluster + 1;
    clusterCount = static_cast<uint32_t>(std::min(byTable, byDevice));
    char text[240];
    std::snprintf(text, sizeof(text),
                  "FATX layout found by search: data at sector %lu (computed %lu), %s table, %lu sectors a cluster (superblock says %lu)",
                  static_cast<unsigned long>(dataSector), static_cast<unsigned long>(computedData), wideTable ? "32-bit" : "16-bit",
                  static_cast<unsigned long>(sectorsPerCluster), static_cast<unsigned long>(superblockSectors));
    note = text;
    foundBySearch = true;
    return true;
}

// The cluster size, in 512-byte sectors, that puts the top folder's first subfolder on a folder: eight times the
// superblock's value (it counting 4 KiB sectors), or the value itself. The superblock's value when no subfolder tells.
uint32_t FATXVolume::PickClusterSize(uint32_t rootSector, uint32_t superblockSectors)
{
    std::vector<uint8_t> sector(SECTOR_BYTES);
    if (!reader(context, rootSector, 1, sector.data()))
        return superblockSectors;
    uint32_t subfolder = 0;
    for (size_t offset = 0; offset + sizeof(FATXDirectoryEntry) <= sector.size() && subfolder == 0; offset += sizeof(FATXDirectoryEntry)) {
        FATXDirectoryEntry stored;
        memcpy(&stored, sector.data() + offset, sizeof(stored));
        if (stored.nameLength == END_OF_FOLDER || stored.nameLength == END_OF_FOLDER_ERASED)
            break;
        if (stored.nameLength != DELETED_ENTRY && (stored.attributes & ATTRIBUTE_DIRECTORY) != 0 && stored.firstCluster > rootCluster)
            subfolder = stored.firstCluster;
    }
    if (subfolder == 0)
        return superblockSectors;
    // A subfolder with entries decides first; an empty-looking sector (erased flash, the rest of a cluster) only after.
    uint32_t candidates[] = {superblockSectors * UNIT_SECTOR_SECTORS, superblockSectors};
    uint32_t emptyAt = 0;
    for (uint32_t candidate : candidates) {
        uint64_t at = dataSector + static_cast<uint64_t>(subfolder - 1) * candidate;
        if (at > UINT32_MAX || !reader(context, static_cast<uint32_t>(at), 1, sector.data()))
            continue;
        if (StartsFolder(sector.data()))
            return candidate;
        if (emptyAt == 0 && (sector[0] == END_OF_FOLDER || sector[0] == END_OF_FOLDER_ERASED))
            emptyAt = candidate;
    }
    return emptyAt != 0 ? emptyAt : superblockSectors;
}

FATXVolume::Layout FATXVolume::GetLayout() const
{
    return Layout{sectorsPerCluster, dataSector, clusterCount, wideTable, note, foundBySearch};
}

// --- Clusters

bool FATXVolume::IsLiveEntry(const uint8_t *entry) const
{
    FATXDirectoryEntry stored;
    memcpy(&stored, entry, sizeof(stored));
    return IsEntry(stored) && (stored.firstCluster == 0 || IsDataCluster(stored.firstCluster));
}

bool FATXVolume::HoldsEntries(const std::vector<uint8_t> &folder) const
{
    for (size_t offset = 0; offset + sizeof(FATXDirectoryEntry) <= folder.size(); offset += sizeof(FATXDirectoryEntry)) {
        FATXDirectoryEntry stored;
        memcpy(&stored, folder.data() + offset, sizeof(stored));
        if (stored.nameLength == END_OF_FOLDER || stored.nameLength == END_OF_FOLDER_ERASED)
            return false;
        if (IsLiveEntry(folder.data() + offset))
            return true;
    }
    return false;
}

bool FATXVolume::IsDataCluster(uint32_t cluster) const
{
    if (cluster == 0 || cluster >= clusterCount)
        return false;
    uint64_t lastSector = dataSector + static_cast<uint64_t>(cluster) * sectorsPerCluster;
    return lastSector <= UINT32_MAX;
}

bool FATXVolume::NextCluster(uint32_t cluster, uint32_t *next)
{
    uint32_t entryBytes = wideTable ? 4 : 2;
    uint64_t offset = static_cast<uint64_t>(cluster) * entryBytes;
    uint32_t sector = tableSector + static_cast<uint32_t>(offset / SECTOR_BYTES);
    if (sector != cachedSector) {
        tableCache.resize(SECTOR_BYTES);
        if (!reader(context, sector, 1, tableCache.data())) {
            cachedSector = UINT32_MAX;
            Describe("the cluster table sector %lu (cluster %lu's entry) could not be read", static_cast<unsigned long>(sector),
                     static_cast<unsigned long>(cluster));
            return false;
        }
        cachedSector = sector;
    }
    size_t within = offset % SECTOR_BYTES;
    if (wideTable) {
        memcpy(next, tableCache.data() + within, sizeof(*next));
        return true;
    }
    uint16_t narrow;
    memcpy(&narrow, tableCache.data() + within, sizeof(narrow));
    // The 16-bit end and reserved values stand for the 32-bit ones.
    *next = narrow >= 0xFFF0 ? 0xFFFF0000u | narrow : narrow;
    return true;
}

bool FATXVolume::ReadClusters(uint32_t cluster, uint32_t count, void *buffer)
{
    uint32_t first = dataSector + (cluster - 1) * sectorsPerCluster;
    return reader(context, first, count * sectorsPerCluster, buffer);
}

// --- Folders

bool FATXVolume::ReadDirectory(uint32_t firstCluster, std::vector<Entry> *entries)
{
    entries->clear();
    std::vector<uint8_t> cluster(static_cast<size_t>(sectorsPerCluster) * SECTOR_BYTES);
    // The clusters read so far: a chain that comes back to one loops, and fails the listing.
    std::vector<bool> visited(clusterCount, false);
    uint32_t current = firstCluster;
    for (uint32_t followed = 0; IsDataCluster(current); followed++) {
        if (visited[current]) {
            Describe("the folder at cluster %lu loops: its chain returns to cluster %lu", static_cast<unsigned long>(firstCluster),
                     static_cast<unsigned long>(current));
            entries->clear();
            return false;
        }
        if (followed == MAX_FOLDER_CLUSTERS) {
            Describe("the folder at cluster %lu is longer than %lu clusters", static_cast<unsigned long>(firstCluster),
                     static_cast<unsigned long>(MAX_FOLDER_CLUSTERS));
            entries->clear();
            return false;
        }
        visited[current] = true;
        if (!ReadClusters(current, 1, cluster.data())) {
            entries->clear();
            return false;
        }
        for (size_t offset = 0; offset + sizeof(FATXDirectoryEntry) <= cluster.size(); offset += sizeof(FATXDirectoryEntry)) {
            FATXDirectoryEntry stored;
            memcpy(&stored, cluster.data() + offset, sizeof(stored));
            if (stored.nameLength == END_OF_FOLDER || stored.nameLength == END_OF_FOLDER_ERASED)
                return true;
            if (stored.nameLength == DELETED_ENTRY)
                continue;
            // Bytes that are no entry (left in the folder's cluster by an earlier use of the device) are skipped: the
            // console's file system keeps them and puts new entries after them.
            if (!IsLiveEntry(cluster.data() + offset)) {
                skippedEntries++;
                continue;
            }
            Entry entry;
            entry.entry.name.assign(stored.name, stored.nameLength);
            entry.entry.isDirectory = (stored.attributes & ATTRIBUTE_DIRECTORY) != 0;
            entry.entry.size = entry.entry.isDirectory ? 0 : stored.size;
            entry.entry.isReadOnly = (stored.attributes & ATTRIBUTE_READ_ONLY) != 0;
            entry.entry.isHidden = (stored.attributes & ATTRIBUTE_HIDDEN) != 0;
            entry.entry.lastWriteTime = SecondsOf(stored.modifiedDate, stored.modifiedTime);
            entry.firstCluster = stored.firstCluster;
            entries->push_back(std::move(entry));
        }
        if (!NextCluster(current, &current)) {
            entries->clear();
            return false;
        }
    }
    return true;
}

bool FATXVolume::Find(const char *path, Entry *found, storage::ListResult *failure)
{
    found->entry = storage::DirectoryEntry{};
    found->entry.isDirectory = true;
    found->firstCluster = rootCluster;
    size_t position = 0;
    std::vector<Entry> entries;
    for (std::string_view part = NextPart(path, &position); !part.empty(); part = NextPart(path, &position)) {
        if (!found->entry.isDirectory) {
            *failure = storage::ListResult::NOT_FOUND;
            return false;
        }
        if (!ReadDirectory(found->firstCluster, &entries)) {
            *failure = storage::ListResult::FAILED;
            return false;
        }
        bool matched = false;
        for (Entry &entry : entries) {
            if (entry.entry.name.size() == part.size() && strncasecmp(entry.entry.name.c_str(), part.data(), part.size()) == 0) {
                *found = std::move(entry);
                matched = true;
                break;
            }
        }
        if (!matched) {
            *failure = storage::ListResult::NOT_FOUND;
            return false;
        }
    }
    return true;
}

storage::ListResult FATXVolume::ListDirectory(const char *path, std::vector<storage::DirectoryEntry> *entries)
{
    entries->clear();
    skippedEntries = 0;
    Entry folder;
    storage::ListResult failure = storage::ListResult::FAILED;
    if (!Find(path, &folder, &failure))
        return failure;
    if (!folder.entry.isDirectory)
        return storage::ListResult::NOT_A_FOLDER;
    std::vector<Entry> found;
    if (!ReadDirectory(folder.firstCluster, &found))
        return storage::ListResult::FAILED;
    for (Entry &entry : found)
        entries->push_back(std::move(entry.entry));
    return storage::ListResult::SUCCESS;
}

// --- Files

ReadFileResult FATXVolume::ReadFile(const char *path, size_t maxBytes, std::vector<uint8_t> *contents, size_t *fileSize)
{
    contents->clear();
    skippedEntries = 0;
    Entry file;
    storage::ListResult failure = storage::ListResult::FAILED;
    if (!Find(path, &file, &failure))
        return failure == storage::ListResult::NOT_FOUND ? ReadFileResult::NOT_FOUND : ReadFileResult::FAILED;
    if (file.entry.isDirectory)
        return ReadFileResult::IS_A_FOLDER;
    if (fileSize != nullptr)
        *fileSize = file.entry.size;
    if (file.entry.size > maxBytes)
        return ReadFileResult::TOO_LARGE;
    size_t clusterBytes = static_cast<size_t>(sectorsPerCluster) * SECTOR_BYTES;
    size_t clusters = (file.entry.size + clusterBytes - 1) / clusterBytes;
    std::vector<uint8_t> data(clusters * clusterBytes);
    uint32_t current = file.firstCluster;
    size_t done = 0;
    while (done < clusters) {
        if (!IsDataCluster(current))
            return ReadFileResult::FAILED;
        // Clusters that follow each other on the volume are read in one go.
        uint32_t run = 1;
        uint32_t next;
        if (!NextCluster(current, &next))
            return ReadFileResult::FAILED;
        while (done + run < clusters && next == current + run) {
            run++;
            if (!NextCluster(current + run - 1, &next))
                return ReadFileResult::FAILED;
        }
        if (!ReadClusters(current, run, data.data() + done * clusterBytes))
            return ReadFileResult::FAILED;
        done += run;
        current = next;
    }
    data.resize(file.entry.size);
    *contents = std::move(data);
    return ReadFileResult::SUCCESS;
}

}  // namespace xodk::console::memory_units
