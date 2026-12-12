// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The titles in the title folders (titles.hpp), each named from its XBE's certificate (xodk::title::ReadTitleName).

#include "titles.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <strings.h>
#include <sys/stat.h>
#include <xodk.hpp>
#include "dash_settings.hpp"

namespace dash::titles {

namespace {

// Everything in folder and its subfolders, in bytes.
uint64_t MeasureFolder(const std::string &folder)
{
    uint64_t bytes = 0;
    std::vector<xodk::console::storage::DirectoryEntry> entries;
    if (xodk::console::storage::ListDirectory(folder.c_str(), &entries) != xodk::console::storage::ListResult::SUCCESS)
        return 0;
    for (const xodk::console::storage::DirectoryEntry &entry : entries)
        bytes += entry.isDirectory ? MeasureFolder(folder + "\\" + entry.name) : entry.size;
    return bytes;
}

bool IsXbe(const std::string &name)
{
    if (name.size() < 4)
        return false;
    std::string ending = name.substr(name.size() - 4);
    for (char &character : ending) {
        if (character >= 'A' && character <= 'Z')
            character = static_cast<char>(character - 'A' + 'a');
    }
    return ending == ".xbe";
}

// Puts titles (one folder's) in the order the TITLES tab shows them: by folder name, a folder's XBEs together by file
// name, letters in either case alike.
void SortTitles(std::vector<InstalledTitle> &titles)
{
    std::sort(titles.begin(), titles.end(), [](const InstalledTitle &left, const InstalledTitle &right) {
        if (left.folder != right.folder)
            return strcasecmp(left.folder.c_str(), right.folder.c_str()) < 0;
        return strcasecmp(left.file.c_str(), right.file.c_str()) < 0;
    });
}

std::mutex publishedLock;
std::vector<InstalledTitle> published;

}  // namespace

std::optional<InstalledTitle> DescribeTitle(const std::string &path, bool measure)
{
    struct stat status{};
    if (stat(path.c_str(), &status) != 0 || S_ISDIR(status.st_mode))
        return std::nullopt;
    size_t lastSeparator = path.find_last_of('\\');
    std::string folderPath = lastSeparator == std::string::npos ? path : path.substr(0, lastSeparator);
    std::string file = lastSeparator == std::string::npos ? path : path.substr(lastSeparator + 1);
    size_t folderStart = folderPath.find_last_of('\\');
    std::string location = folderStart == std::string::npos ? folderPath : folderPath.substr(0, folderStart);
    std::string folder = folderStart == std::string::npos ? folderPath : folderPath.substr(folderStart + 1);
    std::string certificateName = xodk::title::ReadTitleName(path.c_str());
    std::string name = certificateName.empty() ? folder : certificateName;
    return InstalledTitle{name, certificateName, folder, file, path, location, location, false, measure ? MeasureFolder(folderPath) : 0, status.st_mtime};
}

void ListFolder(const std::string &folder, const std::string &location, bool deployFolder, TitleList *list)
{
    list->listedFolders.push_back(ListedFolder{folder, location});
    std::vector<xodk::console::storage::DirectoryEntry> folders;
    if (xodk::console::storage::ListDirectory(folder.c_str(), &folders) != xodk::console::storage::ListResult::SUCCESS)
        return;
    std::vector<InstalledTitle> found;
    std::vector<Subfolder> subfolders;
    for (const xodk::console::storage::DirectoryEntry &entry : folders) {
        if (!entry.isDirectory)
            continue;
        // A drive's top folder is "E:\", which keeps its backslash; any other folder has none at its end.
        std::string folderPath = folder.back() == '\\' ? folder + entry.name : folder + "\\" + entry.name;
        std::vector<xodk::console::storage::DirectoryEntry> files;
        if (xodk::console::storage::ListDirectory(folderPath.c_str(), &files) != xodk::console::storage::ListResult::SUCCESS)
            continue;
        bool hasTitle = false;
        for (const xodk::console::storage::DirectoryEntry &file : files) {
            if (file.isDirectory || !IsXbe(file.name))
                continue;
            std::optional<InstalledTitle> title = DescribeTitle(folderPath + "\\" + file.name, deployFolder);
            if (title) {
                title->location = location;
                title->parent = folder;
                title->inDeployFolder = deployFolder;
                found.push_back(*title);
                hasTitle = true;
            }
        }
        if (!hasTitle)
            subfolders.push_back(Subfolder{entry.name, folderPath, folder, location, deployFolder});
    }
    SortTitles(found);
    std::sort(subfolders.begin(), subfolders.end(), [](const Subfolder &left, const Subfolder &right) {
        return strcasecmp(left.name.c_str(), right.name.c_str()) < 0;
    });
    list->titles.insert(list->titles.end(), found.begin(), found.end());
    list->subfolders.insert(list->subfolders.end(), subfolders.begin(), subfolders.end());
}

TitleList FindTitles(const std::function<bool(const std::string &location, const std::string &path)> &isOpen)
{
    const settings::DashSettings dashSettings = settings::Get();
    TitleList list;
    for (const std::string &location : dashSettings.titleFolders) {
        bool deployFolder = dashSettings.IsDeployFolder(location);
        size_t firstSubfolder = list.subfolders.size();
        ListFolder(location, location, deployFolder, &list);
        // The open subfolders, and the open ones in them: the list grows while it is walked, so by index.
        for (size_t index = firstSubfolder; index < list.subfolders.size(); index++) {
            const Subfolder subfolder = list.subfolders[index];
            if (isOpen(location, subfolder.path))
                ListFolder(subfolder.path, location, deployFolder, &list);
        }
    }
    return list;
}

bool IsListed(const TitleList &list, const std::string &location, const std::string &folder)
{
    for (const ListedFolder &listed : list.listedFolders) {
        if (strcasecmp(listed.path.c_str(), folder.c_str()) == 0 && strcasecmp(listed.location.c_str(), location.c_str()) == 0)
            return true;
    }
    return false;
}

void Publish(const std::vector<InstalledTitle> &titles)
{
    std::lock_guard lock(publishedLock);
    published = titles;
}

std::vector<InstalledTitle> GetPublished()
{
    std::lock_guard lock(publishedLock);
    return published;
}

}  // namespace dash::titles
