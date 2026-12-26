// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Reading a FATX volume (console/storage/fatx.h, https://xboxdevwiki.net/FATX) through a function that reads its
// sectors: a memory unit's, or an image's in the host tests (tests/memory_units_host). Read-only: folders are listed
// and files read, nothing is written.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include <xodk/console/memory_units.hpp>
#include <xodk/console/storage.hpp>

namespace xodk::console::memory_units {

// Reads sectorCount sectors of SECTOR_BYTES from firstSector into buffer; false when the device could not.
using SectorReader = bool (*)(void *context, uint32_t firstSector, uint32_t sectorCount, void *buffer);

class FATXVolume {
public:
    // Where a volume's parts are: Open's result, which a later Open of the same device may be given to skip looking.
    struct Layout {
        uint32_t sectorsPerCluster = 0;  // 512-byte sectors; 0 for no layout
        uint32_t dataSector = 0;         // cluster 1's first sector
        uint32_t clusterCount = 0;
        bool wideTable = false;
        std::string note;                // how the layout was found, when it was not the usual one
        bool foundBySearch = false;      // found by looking for the top folder: another formatter's layout
    };

    // Reads the superblock at the device's first sector, for a device of deviceSectors sectors. False when there is no
    // FATX volume there, or its layout does not fit the device. known, when given, is an earlier Open's GetLayout().
    [[nodiscard]] bool Open(SectorReader reader, void *context, uint32_t deviceSectors, const Layout *known = nullptr);

    // The layout found by Open.
    [[nodiscard]] Layout GetLayout() const;

    // Set when Open found the layout by looking for the top folder (another formatter's layout); else empty. Such a
    // volume's cluster table and cluster size are inferred.
    [[nodiscard]] const std::string &Note() const
    {
        return note;
    }

    // How many slots the last ListDirectory or ReadFile skipped in the folders it read because they hold no FATX entry
    // (bytes an earlier use of the device left there).
    [[nodiscard]] uint32_t SkippedEntries() const
    {
        return skippedEntries;
    }

    // The folder at path ("\" or "" for the top, "\Saves\Title", "/" also separates), as storage::ListDirectory does.
    [[nodiscard]] storage::ListResult ListDirectory(const char *path, std::vector<storage::DirectoryEntry> *entries);

    // The file at path, whole; at most maxBytes (TOO_LARGE above). contents is replaced; on failure it is left empty.
    // fileSize, when given, gets the file's size whenever the file is found, TOO_LARGE included.
    [[nodiscard]] ReadFileResult ReadFile(const char *path, size_t maxBytes, std::vector<uint8_t> *contents, size_t *fileSize = nullptr);

    // What made the last call fail when the volume itself was at fault (no superblock, a folder entry that is not one),
    // with the volume's layout; empty when nothing did.
    [[nodiscard]] const std::string &Problem() const
    {
        return problem;
    }

private:
    // An entry as a directory cluster stores it, with what lookups need.
    struct Entry {
        storage::DirectoryEntry entry;
        uint32_t firstCluster;
    };

    // Sets Problem() from a printf format.
    [[gnu::format(printf, 2, 3)]] void Describe(const char *format, ...);
    // Sets the console formatter's layout for the device with clusters of clusterSectors sectors; false when it does not fit.
    bool SetLayout(uint32_t deviceSectors, uint32_t clusterSectors);
    // Looks for the top folder when it is not where the usual layout puts it, and sets the layout from where it is.
    bool FindLayout(uint32_t deviceSectors);
    // The cluster size (512-byte sectors) under which the top folder's first subfolder is a folder.
    uint32_t PickClusterSize(uint32_t rootSector, uint32_t superblockSectors);
    // The cluster table entry of cluster, or 0 when it cannot be read.
    // The cluster after cluster in its chain (an end value past the last); false when the table could not be read.
    [[nodiscard]] bool NextCluster(uint32_t cluster, uint32_t *next);
    // Whether the 64-byte folder slot at entry holds a FATX entry whose first cluster is in the volume (or none, for an
    // empty file).
    bool IsLiveEntry(const uint8_t *entry) const;
    // Whether folder (a folder's first sectors) holds a live entry before its end marker; slots that hold no entry are
    // passed over.
    bool HoldsEntries(const std::vector<uint8_t> &folder) const;
    // Whether cluster is a cluster of the volume's data area.
    bool IsDataCluster(uint32_t cluster) const;
    // Reads count whole clusters from cluster on into buffer.
    bool ReadClusters(uint32_t cluster, uint32_t count, void *buffer);
    // The entries of the folder whose chain starts at firstCluster; false when a cluster could not be read or holds an
    // entry whose name is not FATX text.
    bool ReadDirectory(uint32_t firstCluster, std::vector<Entry> *entries);
    // Follows path from the top folder; false when a part is missing or a file is followed into. The top folder is an
    // entry with isDirectory and the root cluster.
    bool Find(const char *path, Entry *found, storage::ListResult *failure);

    SectorReader reader = nullptr;   // the device's sectors
    void *context = nullptr;         // passed to reader
    uint32_t sectorsPerCluster = 0;  // from the superblock
    uint32_t rootCluster = 0;        // the top folder's first cluster
    uint32_t clusterCount = 0;       // entries in the cluster table, the two reserved ones included
    bool wideTable = false;          // 32-bit cluster table entries (65520 clusters or more), else 16-bit
    uint32_t tableSector = 0;        // the cluster table's first sector
    uint32_t dataSector = 0;         // cluster 1's first sector
    std::vector<uint8_t> tableCache; // one sector of the cluster table, the one last read
    uint32_t cachedSector = UINT32_MAX; // which sector tableCache holds
    std::string problem;             // Problem()
    std::string note;                // Note()
    bool foundBySearch = false;      // Layout::foundBySearch
    uint32_t skippedEntries = 0;     // SkippedEntries()
    uint32_t consoleTopSector = 0;   // where the console's layout puts the top folder, and the first byte there
    unsigned consoleTopByte = 0;
};

}  // namespace xodk::console::memory_units
