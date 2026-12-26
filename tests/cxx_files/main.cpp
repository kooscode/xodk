// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// C++ files test: <fstream> and <filesystem> on the console, on libc++'s Windows code over XODK's wide Win32 functions
// (src/runtime/win32/wide_files.cpp). It works in a folder of the title's own in E:\UDATA (saves::PrepareTitleFolder),
// which it removes at the end, and reads the files on its disc (D:). Groups: path manipulation; fstream round trips in
// every open mode with seeks and tells; opening by const char *, std::string, const wchar_t * and std::filesystem::path;
// the example in <xodk/console/saves.hpp>; the disc; the filesystem operations; directory iteration; the current
// directory and the temporary folder; what the console cannot do (links), which must fail with errc::not_supported;
// and names: spaces, FATX's 42-character limit (and the drive's own, from pathconf, with safe saves), MAX_PATH,
// characters FATX may not hold. Each check prints
// "cxx_files: PASS ...", "FAIL ..." or "INFO ..." to the debug output, and the run ends with
// "cxx_files: done, N passed, M failed".

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <dirent.h>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <xodk.hpp>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <utime.h>
#include <vector>

#include "test_status.hpp"

namespace fs = std::filesystem;
namespace saves = xodk::console::saves;
namespace status = tests::status;

namespace {

int passes = 0;
int failures = 0;

void Check(bool passed, const char *check, const std::string &detail = {})
{
    if (passed)
        passes++;
    else
        failures++;
    status::Report(passed ? status::Verdict::PASS : status::Verdict::FAIL, "cxx_files: %s %s %s\n", passed ? "PASS" : "FAIL", check, detail.c_str());
}

void Inform(const char *check, const std::string &detail)
{
    status::Report(status::Verdict::INFO, "cxx_files: INFO %s %s\n", check, detail.c_str());
}

// An error code as the log shows it: its category, value and message.
std::string Describe(const std::error_code &error)
{
    if (!error)
        return "no error";
    return std::format("{} {} ({})", error.category().name(), error.value(), error.message());
}

// The whole of file, read with mode; empty when it does not open.
std::string ReadAll(const fs::path &file, std::ios::openmode mode = std::ios::binary)
{
    std::ifstream stream(file, mode);
    return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

// Writes contents to file with mode; whether it opened and all of it was written.
bool WriteAll(const fs::path &file, std::string_view contents, std::ios::openmode mode = std::ios::binary)
{
    std::ofstream stream(file, mode);
    if (!stream.is_open())
        return false;
    stream.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    stream.close();
    return !stream.fail();
}

// The folder the test works in, under the title's folder in E:\UDATA; set by main.
fs::path work;

// --- Paths

void CheckPaths()
{
    fs::path file("E:\\UDATA\\folder\\name.tar.gz");
    Check(file.filename() == "name.tar.gz" && file.stem() == "name.tar" && file.extension() == ".gz", "filename, stem, extension",
          file.filename().string());
    Check(file.parent_path() == "E:\\UDATA\\folder" && file.root_name() == "E:" && file.root_directory() == "\\", "parent, root name, root directory",
          file.parent_path().string());
    Check(file.is_absolute() && fs::path("folder\\file").is_relative() && !fs::path("\\folder").is_absolute(), "absolute and relative");
    Check((fs::path("E:\\a") / "b" / "c.txt").string() == "E:\\a\\b\\c.txt", "operator/", (fs::path("E:\\a") / "b" / "c.txt").string());
    Check(fs::path("E:/a/./b/../c").lexically_normal() == "E:\\a\\c", "lexically_normal", fs::path("E:/a/./b/../c").lexically_normal().string());
    Check(fs::path("E:\\a\\b").generic_string() == "E:/a/b", "generic_string", fs::path("E:\\a\\b").generic_string());
    Check(fs::path("E:\\a\\b\\c").lexically_relative("E:\\a") == "b\\c", "lexically_relative");
    fs::path renamed = file;
    renamed.replace_extension(".zip");
    Check(renamed.filename() == "name.tar.zip", "replace_extension", renamed.string());
    Check(fs::path(L"E:\\wide").string() == "E:\\wide" && fs::path(u8"E:\\caf\u00e9").wstring() == L"E:\\caf\u00e9",
          "narrow, wide and UTF-8 forms");
}

// --- fstream in every open mode

void CheckOpenModes()
{
    fs::path file = work / "modes.bin";

    Check(WriteAll(file, "first line\nsecond line\n", std::ios::out), "out (text)");
    std::ifstream lines(file);
    std::string first;
    std::string second;
    std::getline(lines, first);
    std::getline(lines, second);
    lines.close();
    Check(first == "first line" && second == "second line", "in (text) reads the lines back", first + " / " + second);
    // Text and binary are the same on the console: no line ending is changed.
    Check(fs::file_size(file) == 23, "text mode writes \\n as one byte", std::to_string(fs::file_size(file)));

    std::string everyByte;
    for (int value = 0; value < 256; value++)
        everyByte.push_back(static_cast<char>(value));
    Check(WriteAll(file, everyByte, std::ios::out | std::ios::binary) && ReadAll(file) == everyByte, "out | binary round trip of all 256 byte values");

    Check(WriteAll(file, "tail", std::ios::app | std::ios::binary) && ReadAll(file) == everyByte + "tail", "app appends");
    Check(WriteAll(file, "short", std::ios::out | std::ios::trunc | std::ios::binary) && ReadAll(file) == "short", "out | trunc truncates");

    {
        std::fstream both(file, std::ios::in | std::ios::out | std::ios::binary);
        both.seekp(1);
        both.write("HO", 2);
        both.seekg(0);
        std::string contents(5, '\0');
        both.read(contents.data(), 5);
        Check(both.good() && contents == "sHOrt", "in | out overwrites in place and reads back", contents);
    }

    {
        std::fstream fresh(file, std::ios::in | std::ios::out | std::ios::trunc | std::ios::binary);
        fresh << "0123456789";
        fresh.seekg(-4, std::ios::end);
        std::string end;
        fresh >> end;
        Check(fresh.is_open() && end == "6789", "in | out | trunc, seekg from the end", end);
    }

    {
        std::fstream appending(file, std::ios::in | std::ios::app | std::ios::binary);
        appending << "AB";
        appending.seekg(0);
        std::string all;
        appending >> all;
        Check(all == "0123456789AB", "in | app reads all and appends", all);
    }

    {
        std::ofstream atEnd(file, std::ios::in | std::ios::out | std::ios::ate | std::ios::binary);
        Check(atEnd.tellp() == 12, "ate opens at the end", std::to_string(static_cast<long long>(atEnd.tellp())));
    }

    {
        std::ifstream seeking(file, std::ios::binary);
        seeking.seekg(3);
        char third = static_cast<char>(seeking.get());
        seeking.seekg(2, std::ios::cur);
        char sixth = static_cast<char>(seeking.get());
        auto position = seeking.tellg();
        seeking.seekg(0, std::ios::end);
        auto size = seeking.tellg();
        Check(third == '3' && sixth == '6' && position == 7 && size == 12, "seekg from the start, the current position, tellg",
              std::format("{} {} {} {}", third, sixth, static_cast<long long>(position), static_cast<long long>(size)));
    }

    {
        std::ofstream exclusive(file, std::ios::out | std::ios::noreplace);
        Check(!exclusive.is_open(), "noreplace does not open a file that exists");
        fs::path newFile = work / "noreplace.bin";
        std::ofstream created(newFile, std::ios::out | std::ios::noreplace);
        Check(created.is_open(), "noreplace creates a new file");
    }

    std::ifstream missing(work / "missing.bin");
    Check(!missing.is_open() && missing.fail(), "a missing file does not open for reading");
}

// --- Opening by every kind of name

void CheckOpeningNames()
{
    fs::path file = work / "names.txt";
    std::string narrow = file.string();
    std::wstring wide = file.wstring();

    std::ofstream byPointer(narrow.c_str());
    byPointer << "pointer";
    byPointer.close();
    Check(ReadAll(file) == "pointer", "open by const char *", narrow);

    std::ofstream byString(narrow);
    byString << "string";
    byString.close();
    Check(ReadAll(file) == "string", "open by std::string");

    std::ofstream byWide(wide.c_str());
    byWide << "wide";
    byWide.close();
    Check(ReadAll(file) == "wide", "open by const wchar_t *");

    std::ofstream byPath(file);
    byPath << "path";
    byPath.close();
    Check(ReadAll(file) == "path", "open by std::filesystem::path");

    std::fstream reopened;
    reopened.open(file, std::ios::in);
    Check(reopened.is_open() && reopened.rdbuf()->open(file, std::ios::in) == nullptr, "a stream that is open does not open again");
}

// The example in <xodk/console/saves.hpp>, as it is written there.
void WriteProfileExample(const char *data, std::size_t size)
{
    std::string folder;
    if (saves::OpenSave("Profile", &folder) == saves::SaveResult::SUCCESS)
        std::ofstream(folder + "profile.bin", std::ios::binary).write(data, size);
}

void CheckSavesExample()
{
    constexpr char PROFILE[] = "profile data";
    WriteProfileExample(PROFILE, sizeof(PROFILE));
    std::string folder;
    bool opened = saves::OpenSave("Profile", &folder) == saves::SaveResult::SUCCESS;
    std::error_code error;
    auto size = fs::file_size(fs::path(folder) / "profile.bin", error);
    Check(opened && !error && size == sizeof(PROFILE), "the saves.hpp example writes its file", folder);
    if (opened)
        fs::remove_all(folder, error);
}

// --- The disc

void CheckDisc()
{
    Inform("D:", xodk::console::storage::DescribeTitleDrive());
    std::ifstream lines("D:\\disc_file.txt");
    std::string first;
    std::string second;
    std::getline(lines, first);
    std::getline(lines, second);
    Check(lines.good() && first == "line one" && second == "line two", "read D:\\disc_file.txt", first + " / " + second);
    Check(ReadAll(fs::path("D:\\disc_folder") / "inner_file.txt") == "inner file\n", "read a file in a folder on D:");

    std::error_code error;
    auto size = fs::file_size("D:\\disc_file.txt", error);
    Check(!error && size == 18, "file_size on D:", std::format("{} {}", size, Describe(error)));
    Check(fs::is_directory("D:\\disc_folder", error) && fs::is_regular_file("D:\\default.xbe", error), "status on D:");

    std::vector<std::string> names;
    for (const fs::directory_entry &entry : fs::directory_iterator("D:\\", error))
        names.push_back(entry.path().filename().string());
    auto lists = [&names](const char *name) {
        return std::find(names.begin(), names.end(), name) != names.end();
    };
    bool listsFiles = lists("default.xbe") && lists("disc_file.txt") && lists("disc_folder");
    Check(!error && listsFiles, "directory_iterator lists D:\\", std::format("{} entries, {}", names.size(), Describe(error)));

    int found = 0;
    for (auto entry = fs::recursive_directory_iterator("D:\\", error); !error && entry != fs::recursive_directory_iterator(); entry.increment(error)) {
        if (entry->path().filename() == "inner_file.txt" && entry.depth() == 1)
            found++;
    }
    Check(!error && found == 1, "recursive_directory_iterator finds D:\\disc_folder\\inner_file.txt at depth 1", Describe(error));

    // A title started from the disc cannot write to it; one started from the hard disk can write to its folder.
    std::ofstream written("D:\\written.txt");
    Inform("writing to D:", written.is_open() ? "opens (D: is a folder on the hard disk)" : "does not open (D: is the disc)");
    if (written.is_open()) {
        written.close();
        fs::remove("D:\\written.txt", error);
    }
}

// --- Filesystem operations

void CheckOperations()
{
    std::error_code error;
    fs::path folder = work / "operations";
    Check(fs::create_directory(folder, error) && !error, "create_directory makes a new folder", Describe(error));
    Check(!fs::create_directory(folder, error) && !error, "create_directory on a folder that exists does nothing", Describe(error));
    Check(fs::create_directories(folder / "a" / "b" / "c", error) && fs::is_directory(folder / "a" / "b" / "c"), "create_directories", Describe(error));

    fs::path file = folder / "file.txt";
    WriteAll(file, "contents");
    Check(fs::exists(file) && fs::is_regular_file(file) && !fs::is_directory(file) && fs::file_size(file) == 8, "exists, is_regular_file, file_size");
    fs::file_status fileStatus = fs::status(file);
    Check(fileStatus.type() == fs::file_type::regular && (fileStatus.permissions() & fs::perms::owner_write) != fs::perms::none, "status",
          std::format("permissions {:o}", static_cast<unsigned>(fileStatus.permissions())));
    Check(!fs::exists(folder / "missing", error) && !error && fs::status(folder / "missing").type() == fs::file_type::not_found,
          "a missing file does not exist, without an error", Describe(error));
    Check(fs::hard_link_count(file) == 1 && !fs::is_symlink(file) && fs::symlink_status(file).type() == fs::file_type::regular,
          "one link, no symbolic link");
    Check(!fs::is_empty(file) && fs::is_empty(folder / "a" / "b" / "c"), "is_empty for a file and a folder");

    try {
        static_cast<void>(fs::file_size(folder / "missing"));
        Check(false, "file_size of a missing file throws");
    } catch (const fs::filesystem_error &thrown) {
        Check(thrown.code() == std::errc::no_such_file_or_directory, "file_size of a missing file throws filesystem_error", thrown.what());
    }

    auto now = fs::file_time_type::clock::now();
    auto earlier = std::chrono::floor<std::chrono::seconds>(now) - std::chrono::hours(48);
    fs::last_write_time(file, earlier, error);
    auto readBack = fs::last_write_time(file);
    auto difference = std::chrono::abs(std::chrono::duration_cast<std::chrono::seconds>(readBack - earlier));
    // FATX keeps times in 2-second steps.
    Check(!error && difference <= std::chrono::seconds(2), "last_write_time set and read back",
          std::format("{} s off, {}", difference.count(), Describe(error)));

    fs::path renamed = folder / "renamed.txt";
    fs::rename(file, renamed, error);
    Check(!error && !fs::exists(file) && ReadAll(renamed) == "contents", "rename a file", Describe(error));
    WriteAll(file, "replacement");
    fs::rename(file, renamed, error);
    Check(!error && !fs::exists(file) && ReadAll(renamed) == "replacement", "rename over a file that exists", Describe(error));
    fs::rename(folder / "a", folder / "z", error);
    Check(!error && fs::is_directory(folder / "z" / "b" / "c"), "rename a folder", Describe(error));

    fs::path copy = folder / "copy.txt";
    Check(fs::copy_file(renamed, copy, error) && ReadAll(copy) == "replacement", "copy_file", Describe(error));
    Check(!fs::copy_file(renamed, copy, error) && error == std::errc::file_exists, "copy_file onto a file that exists fails", Describe(error));
    WriteAll(renamed, "newer");
    Check(fs::copy_file(renamed, copy, fs::copy_options::overwrite_existing, error) && ReadAll(copy) == "newer", "copy_file overwrite_existing",
          Describe(error));
    Check(!fs::copy_file(renamed, copy, fs::copy_options::skip_existing, error) && !error, "copy_file skip_existing", Describe(error));
    fs::copy(folder / "z", folder / "copied", fs::copy_options::recursive, error);
    Check(!error && fs::is_directory(folder / "copied" / "b" / "c"), "copy a folder recursively", Describe(error));

    fs::resize_file(copy, 2, error);
    Check(!error && ReadAll(copy) == "ne", "resize_file shrinks", Describe(error));
    fs::resize_file(copy, 6, error);
    std::string grown = ReadAll(copy);
    std::string grownBytes;
    for (char byte : grown)
        grownBytes += std::format("{:02x}", static_cast<unsigned char>(byte));
    Check(!error && grown == std::string("ne\0\0\0\0", 6), "resize_file grows with zeros", grownBytes + ", " + Describe(error));

    Check(fs::equivalent(copy, folder / "z" / ".." / "copy.txt") && !fs::equivalent(copy, renamed), "equivalent");
    Check(fs::canonical(folder / "z" / ".." / "copy.txt") == copy, "canonical", fs::canonical(folder / "z" / ".." / "copy.txt").string());
    Check(fs::weakly_canonical(folder / "z" / ".." / "not_yet" / "x.txt") == folder / "not_yet" / "x.txt", "weakly_canonical");

    fs::space_info space = fs::space(work, error);
    Check(!error && space.capacity > 0 && space.available <= space.capacity && space.free <= space.capacity, "space",
          std::format("{} MB free of {} MB, {}", space.available >> 20, space.capacity >> 20, Describe(error)));

    fs::permissions(copy, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write, fs::perm_options::remove, error);
    bool readOnly = (fs::status(copy).permissions() & fs::perms::owner_write) == fs::perms::none;
    std::ofstream refused(copy, std::ios::app);
    Check(!error && readOnly && !refused.is_open(), "permissions: removing write makes the file read-only", Describe(error));
    fs::permissions(copy, fs::perms::owner_write, fs::perm_options::add, error);
    Check(!error && (fs::status(copy).permissions() & fs::perms::owner_write) != fs::perms::none, "permissions: adding write", Describe(error));

    Check(fs::remove(copy, error) && !error && !fs::exists(copy), "remove a file", Describe(error));
    Check(!fs::remove(copy, error) && !error, "remove a missing file returns false", Describe(error));
    Check(!fs::remove(folder / "z", error) && error == std::errc::directory_not_empty, "remove a folder that is not empty fails", Describe(error));
    Check(fs::remove(folder / "z" / "b" / "c", error) && !error, "remove an empty folder", Describe(error));
    std::uintmax_t removed = fs::remove_all(folder, error);
    Check(!error && removed == 7 && !fs::exists(folder), "remove_all", std::format("{} removed, {}", removed, Describe(error)));
}

// --- Directory iteration

void CheckIteration()
{
    std::error_code error;
    fs::path folder = work / "listing";
    fs::create_directories(folder / "sub" / "deeper");
    fs::create_directory(folder / "empty");
    WriteAll(folder / "one.txt", "1");
    WriteAll(folder / "two.txt", "22");
    WriteAll(folder / "sub" / "three.txt", "333");
    WriteAll(folder / "sub" / "deeper" / "four.txt", "4444");

    std::vector<std::string> names;
    for (const fs::directory_entry &entry : fs::directory_iterator(folder, error))
        names.push_back(entry.path().filename().string() + (entry.is_directory() ? "\\" : std::format(" {}", entry.file_size())));
    std::ranges::sort(names);
    std::string listed;
    for (const std::string &name : names)
        listed += name + "; ";
    Check(!error && names == std::vector<std::string>{"empty\\", "one.txt 1", "sub\\", "two.txt 2"}, "directory_iterator", listed);

    auto emptyBegin = fs::directory_iterator(folder / "empty", error);
    Check(!error && emptyBegin == fs::directory_iterator(), "an empty folder lists nothing, without an error", Describe(error));

    fs::directory_iterator missing(folder / "missing", error);
    Check(error == std::errc::no_such_file_or_directory, "a missing folder fails", Describe(error));
    fs::directory_iterator ofFile(folder / "one.txt", error);
    Check(static_cast<bool>(error), "a file is not a folder to list", Describe(error));

    std::vector<std::string> tree;
    for (auto entry = fs::recursive_directory_iterator(folder, error); !error && entry != fs::recursive_directory_iterator(); entry.increment(error))
        tree.push_back(std::format("{}:{}", entry.depth(), entry->path().lexically_relative(folder).generic_string()));
    std::ranges::sort(tree);
    std::string walked;
    for (const std::string &line : tree)
        walked += line + "; ";
    std::vector<std::string> expected{"0:empty", "0:one.txt", "0:sub", "0:two.txt", "1:sub/deeper", "1:sub/three.txt", "2:sub/deeper/four.txt"};
    Check(!error && tree == expected, "recursive_directory_iterator", walked);

    bool skipped = false;
    bool enteredSkipped = false;
    for (auto entry = fs::recursive_directory_iterator(folder); entry != fs::recursive_directory_iterator(); ++entry) {
        if (entry->path().filename() == "sub") {
            entry.disable_recursion_pending();
            skipped = true;
        }
        enteredSkipped = enteredSkipped || entry->path().filename() == "three.txt";
    }
    Check(skipped && !enteredSkipped, "disable_recursion_pending leaves a folder out");
}

// --- The current directory and the temporary folder

void CheckCurrentDirectory()
{
    std::error_code error;
    fs::path start = fs::current_path(error);
    Check(!error && start == "D:\\", "current_path starts as D:\\", start.string());
    fs::current_path(work, error);
    Check(!error && fs::current_path() == work, "current_path set", fs::current_path().string());

    WriteAll("relative.txt", "relative");
    Check(fs::exists(work / "relative.txt") && fs::absolute("relative.txt") == work / "relative.txt", "a relative path is in the current directory",
          fs::absolute("relative.txt").string());
    std::string parentSpelling = "..\\" + work.filename().string() + "\\.\\relative.txt";
    FILE *viaC = std::fopen(parentSpelling.c_str(), "rb");
    Check(viaC != nullptr, "the C library resolves . and .. as filesystem does", parentSpelling);
    if (viaC != nullptr)
        std::fclose(viaC);
    fs::remove("relative.txt", error);

    fs::current_path(work / "missing", error);
    Check(error == std::errc::no_such_file_or_directory && fs::current_path() == work, "current_path to a missing folder fails", Describe(error));
    fs::current_path(start, error);
    Check(!error && fs::current_path() == start, "current_path restored");

    fs::path temporary = fs::temp_directory_path(error);
    Check(!error && fs::is_directory(temporary), "temp_directory_path is a folder", temporary.string() + ", " + Describe(error));
}

// --- What the console cannot do

void CheckUnsupported()
{
    std::error_code error;
    fs::path file = work / "target.txt";
    WriteAll(file, "target");

    fs::create_symlink(file, work / "link.txt", error);
    Check(error == std::errc::not_supported, "create_symlink fails with not_supported", Describe(error));
    fs::create_directory_symlink(work, work / "folder_link", error);
    Check(error == std::errc::not_supported, "create_directory_symlink fails with not_supported", Describe(error));
    fs::create_hard_link(file, work / "hard_link.txt", error);
    Check(error == std::errc::not_supported, "create_hard_link fails with not_supported", Describe(error));
    fs::path target = fs::read_symlink(file, error);
    Check(error == std::errc::not_supported && target.empty(), "read_symlink fails with not_supported", Describe(error));
    fs::copy_symlink(file, work / "copied_link.txt", error);
    Check(error == std::errc::not_supported, "copy_symlink fails with not_supported", Describe(error));
    Check(!fs::exists(work / "link.txt") && !fs::exists(work / "hard_link.txt") && !fs::exists(work / "copied_link.txt"), "nothing was created");

    // Permissions are the read-only attribute: the write bits set or clear it, the other bits are not kept (as on Windows).
    fs::permissions(file, fs::perms::owner_exec | fs::perms::group_read, fs::perm_options::add, error);
    Inform("permissions beyond read-only", std::format("{}, permissions now {:o}", Describe(error), static_cast<unsigned>(fs::status(file).permissions())));

    try {
        fs::create_symlink(file, work / "link.txt");
        Check(false, "create_symlink throws without an error code");
    } catch (const fs::filesystem_error &thrown) {
        Check(thrown.code() == std::errc::not_supported, "create_symlink throws filesystem_error without an error code", thrown.what());
    }
    fs::remove(file, error);
}

// --- Names

// Writes a file named name in folder with fstream, reads it back, finds it in the listing and removes it, then makes a
// folder of that name with create_directory and removes it; a check when mustWork is set, otherwise what happened.
void TryName(const fs::path &folder, const fs::path &name, bool mustWork, const char *what)
{
    fs::path file = folder / name;
    bool written = WriteAll(file, "named");
    bool readBack = written && ReadAll(file) == "named";
    std::error_code listError;
    bool listed = false;
    for (const fs::directory_entry &entry : fs::directory_iterator(folder, listError))
        listed = listed || entry.path().filename() == name;
    std::error_code removeError;
    bool removed = fs::remove(file, removeError);
    std::error_code folderError;
    bool folderMade = fs::create_directory(file, folderError);
    if (folderMade)
        fs::remove(file, removeError);
    std::string detail = std::format("{} ({} bytes): file {}{}{}, folder {}", what, name.string().size(), written ? "written" : "not written",
                                     readBack ? ", read back" : "", listed ? ", listed" : "", folderMade ? "made" : Describe(folderError));
    if (mustWork)
        Check(written && readBack && listed && removed && folderMade && !removeError, "name", detail);
    else
        Inform("name", detail);
}

void CheckNames()
{
    std::error_code error;
    fs::path folder = work / "folder with spaces";
    Check(fs::create_directory(folder, error) && !error, "a folder with spaces", Describe(error));
    TryName(folder, "file with spaces.txt", true, "spaces");
    TryName(folder, std::string(38, 'n') + ".txt", true, "42 characters, FATX's longest");
    TryName(folder, std::string(39, 'n') + ".txt", false, "43 characters");
    TryName(folder, std::string(60, 'n') + ".txt", false, "64 characters");
    TryName(folder, fs::path(u8"caf\u00e9.txt"), false, "non-ASCII (UTF-8 to the kernel)");
    TryName(folder, "star*.txt", false, "a '*'");

    // The drive's own limit (pathconf), and safe saves of names that use all of it.
    namespace safe_save = xodk::runtime::files::safe_save;
    long longest = pathconf(folder.string().c_str(), _PC_NAME_MAX);
    Check(longest == 42 || longest == 255, "pathconf's longest name (FATX 42, exFAT 255)",
          std::format("{} on {}", longest, xodk::console::storage::GetFileSystemName(folder.string().c_str())));
    // A whole path stays under MAX_PATH (260) as well, so exFAT's 255-character names fit only near a drive's root: the
    // long save here is 100 characters there.
    size_t savedLength = std::min<size_t>(longest > 0 ? longest : 42, 100);
    std::string longestName = (folder / std::string(savedLength, 's')).string();
    Check(safe_save::ReplaceFileContents(longestName.c_str(), std::string_view("saved")) == safe_save::Result::SUCCESS && fs::exists(longestName),
          "a safe save of a long name the drive takes", std::format("{} characters", savedLength));
    std::string overName = (folder / std::string(longest > 0 ? longest + 1 : 43, 's')).string();
    Check(safe_save::ReplaceFileContents(overName.c_str(), std::string_view("x")) == safe_save::Result::NAME_TOO_LONG,
          "a safe save of one character more than the drive takes", "");
    std::string pastMaxPath = (folder / std::string(230, 'p')).string();
    safe_save::Result pastResult = safe_save::ReplaceFileContents(pastMaxPath.c_str(), std::string_view("x"));
    std::error_code pastError;
    Check(pastResult != safe_save::Result::SUCCESS && !fs::exists(pastMaxPath, pastError), "a path past MAX_PATH fails without stopping the title",
          std::format("{} bytes: {}", pastMaxPath.size(), safe_save::DescribeResult(pastResult)));

    fs::path tooLong = folder;
    for (int level = 0; level < 10; level++)
        tooLong /= std::string(30, 'd');
    fs::create_directories(tooLong, error);
    Check(static_cast<bool>(error), "a path past MAX_PATH fails with an error", std::format("{} bytes: {}", tooLong.string().size(), Describe(error)));

    std::wstring unpaired = (folder / L"x").wstring();
    unpaired.back() = static_cast<wchar_t>(0xD800);
    std::ofstream invalid(unpaired.c_str());
    Check(!invalid.is_open() && !fs::exists(fs::path(unpaired), error), "a wide name with an unpaired surrogate does not open", Describe(error));

    std::uintmax_t removed = fs::remove_all(folder, error);
    Check(!error && !fs::exists(folder), "remove_all the names", std::format("{} removed", removed));
}

// The POSIX calls ported C code uses on the same files: a directory read entry by entry, the drive's space, a file's
// times, its read-only attribute and its length by path.
void CheckPosixCalls()
{
    fs::path folder = work / "posix";
    std::error_code error;
    fs::create_directory(folder, error);
    fs::create_directory(folder / "inner", error);
    WriteAll(folder / "one.txt", "0123456789", std::ios::out | std::ios::binary);
    WriteAll(folder / "two.txt", "two", std::ios::out | std::ios::binary);
    for (int pass = 0; pass < 2; pass++) {
        DIR *directory = opendir(folder.string().c_str());
        int files = 0;
        int folders = 0;
        bool named = false;
        if (directory != nullptr && pass == 1) {
            readdir(directory);
            rewinddir(directory);
        }
        while (directory != nullptr) {
            const dirent *entry = readdir(directory);
            if (entry == nullptr)
                break;
            (entry->d_type == DT_DIR ? folders : files)++;
            named = named || (std::string_view(entry->d_name) == "one.txt" && entry->d_type == DT_REG);
        }
        Check(directory != nullptr && files == 2 && folders == 1 && named, pass == 0 ? "opendir, readdir" : "rewinddir starts over",
              std::format("{} files, {} folders", files, folders));
        if (directory != nullptr)
            Check(closedir(directory) == 0, "closedir");
    }
    DIR *empty = opendir((folder / "inner").string().c_str());
    Check(empty != nullptr && readdir(empty) == nullptr, "an empty directory has no entries");
    if (empty != nullptr)
        closedir(empty);
    errno = 0;
    Check(opendir((folder / "missing").string().c_str()) == nullptr && errno == ENOENT, "opendir of a missing folder", std::format("errno {}", errno));
    errno = 0;
    Check(opendir((folder / "one.txt").string().c_str()) == nullptr && errno == ENOTDIR, "opendir of a file", std::format("errno {}", errno));

    struct statvfs space {};
    fs::space_info expected = fs::space(folder, error);
    bool measured = statvfs(folder.string().c_str(), &space) == 0;
    std::uintmax_t capacity = static_cast<std::uintmax_t>(space.f_blocks) * space.f_frsize;
    Check(measured && space.f_frsize != 0 && capacity == expected.capacity && space.f_bavail <= space.f_blocks, "statvfs gives filesystem::space's capacity",
          std::format("{} blocks of {}, {} free", space.f_blocks, space.f_frsize, space.f_bavail));

    std::optional<xodk::console::storage::DriveSpace> drive = xodk::console::storage::GetDriveSpace(folder.string().c_str());
    Check(drive.has_value() && drive->clusterBytes != 0 && drive->clusterBytes == space.f_frsize, "GetDriveSpace gives the cluster's size",
          std::format("{} bytes", drive ? drive->clusterBytes : 0));

    std::string one = (folder / "one.txt").string();
    struct utimbuf times {};
    times.actime = 1'700'000'000;
    times.modtime = 1'700'000'000;
    struct stat status {};
    bool timed = utime(one.c_str(), &times) == 0 && stat(one.c_str(), &status) == 0;
    Check(timed && status.st_mtime >= 1'700'000'000 && status.st_mtime <= 1'700'000'002, "utime sets the last write time",
          std::format("{}", static_cast<long long>(status.st_mtime)));
    struct timeval exact[2] = {{1'600'000'000, 0}, {1'600'000'000, 0}};
    timed = utimes(one.c_str(), exact) == 0 && stat(one.c_str(), &status) == 0;
    Check(timed && status.st_mtime >= 1'600'000'000 && status.st_mtime <= 1'600'000'002, "utimes sets the last write time",
          std::format("{}", static_cast<long long>(status.st_mtime)));

    bool locked = chmod(one.c_str(), S_IRUSR) == 0;
    std::FILE *refused = std::fopen(one.c_str(), "r+b");
    Check(locked && refused == nullptr, "chmod without the write bit makes the file read-only");
    if (refused != nullptr)
        std::fclose(refused);
    bool unlocked = chmod(one.c_str(), S_IRUSR | S_IWUSR) == 0;
    std::FILE *allowed = std::fopen(one.c_str(), "r+b");
    Check(unlocked && allowed != nullptr, "chmod with the write bit makes it writable again");
    if (allowed != nullptr)
        std::fclose(allowed);

    Check(truncate(one.c_str(), 4) == 0 && fs::file_size(one, error) == 4, "truncate shortens a file by its path",
          std::format("{} bytes", fs::file_size(one, error)));
    errno = 0;
    Check(truncate((folder / "missing.txt").string().c_str(), 0) == -1 && errno == ENOENT, "truncate of a missing file", std::format("errno {}", errno));
}

}  // namespace

int main()
{
    constexpr int GROUPS = 11;
    status::Start("cxx_files", GROUPS);
    try {
        status::Begin("paths");
        CheckPaths();

        status::Begin("the work folder");
        std::string titleFolder;
        saves::SaveResult prepared = saves::PrepareTitleFolder(&titleFolder);
        Check(prepared == saves::SaveResult::SUCCESS, "PrepareTitleFolder", titleFolder);
        work = fs::path(titleFolder) / "cxx_files";
        std::error_code error;
        fs::remove_all(work, error);
        Check(fs::create_directory(work, error), "the work folder", work.string());

        status::Begin("fstream open modes");
        CheckOpenModes();
        status::Begin("opening by name");
        CheckOpeningNames();
        CheckSavesExample();
        status::Begin("the disc");
        CheckDisc();
        status::Begin("filesystem operations");
        CheckOperations();
        status::Begin("directory iteration");
        CheckIteration();
        status::Begin("current directory and temporary folder");
        CheckCurrentDirectory();
        status::Begin("what the console cannot do");
        CheckUnsupported();
        status::Begin("names");
        CheckNames();
        status::Begin("POSIX directory, space, time and attribute calls");
        CheckPosixCalls();

        std::uintmax_t removed = fs::remove_all(work, error);
        Check(!error && !fs::exists(work), "the work folder removed", std::format("{} removed", removed));
    } catch (const std::exception &thrown) {
        Check(false, "unexpected exception", thrown.what());
    }
    std::printf("cxx_files: done, %d passed, %d failed\n", passes, failures);
    status::Finish();
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
