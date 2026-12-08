// XODK isonator's launcher: mounts a disc image (made from the user's own disc, or a title's `make iso`) as the
// console's disc and starts its title, the way a disc in the drive starts. `xodk isonator` puts a copy beside each image,
// with the title's ID, name and picture, so dashboards list and start the title itself.
//
// Which image:
//   - D:\iso.txt, its first line: an image (F:\titles\Title.iso), a folder holding one, or a kernel path. "none"
//     unmounts the image and starts the dashboard.
//   - without iso.txt, the image in the launcher's own folder.
// In a folder the best image wins: a whole or first-part .iso, then a .cci; a split image's second part is found by the
// mount. The launcher leaves the screen alone, so the title's video mode is the only one set, and shows text only when
// something is wrong.

#include <array>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <xodk.hpp>

namespace {

// In every build of the launcher: `xodk isonator` recognises its launchers by it (and older ones by "OXOS ISO launcher").
constexpr const char *LAUNCHER_NAME = "XODK isonator launcher";
constexpr const char *SETTINGS_FILE = "D:\\iso.txt";
constexpr size_t MOST_ENTRIES_SHOWN = 24;

// Whether the message heading has been shown (the screen is touched only once something is wrong).
bool headingShown = false;

// Prints a line on the screen (after the heading) and on the debug output.
void Say(const std::string &text)
{
    if (!headingShown) {
        headingShown = true;
        xodk::debug::screen::Print("%s\n\n", LAUNCHER_NAME);
    }
    xodk::debug::screen::Print("%s\n", text.c_str());
    xodk::debug::output::Print("isonator: %s\n", text.c_str());
}

// Keeps the message on screen until the console is switched off.
[[noreturn]] void ShowForever()
{
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}

bool EndsWith(std::string_view text, std::string_view ending)
{
    if (text.size() < ending.size())
        return false;
    for (size_t index = 0; index < ending.size(); index++) {
        if ((text[text.size() - ending.size() + index] | 0x20) != (ending[index] | 0x20))
            return false;
    }
    return true;
}

// The first line of the settings file, trimmed of spaces, tabs and quotes, with '/' as '\'; empty without the file.
std::string ReadSettingsLine()
{
    std::string text;
    if (std::FILE *file = std::fopen(SETTINGS_FILE, "rb")) {
        std::array<char, 512> buffer{};
        text.assign(buffer.data(), std::fread(buffer.data(), 1, buffer.size() - 1, file));
        std::fclose(file);
    }
    text = text.substr(0, text.find_first_of("\r\n"));
    size_t first = text.find_first_not_of(" \t\"");
    size_t last = text.find_last_not_of(" \t\"");
    text = first == std::string::npos ? std::string() : text.substr(first, last - first + 1);
    for (char &character : text) {
        if (character == '/')
            character = '\\';
    }
    return text;
}

// The launcher's own folder as a kernel path (D: names it only until the reboot into the disc).
std::string OwnFolder()
{
    std::array<char, 300> image{};
    if (!xodk::title::GetImagePath(image.data(), image.size()))
        return {};
    std::string folder = image.data();
    return folder.substr(0, folder.rfind('\\'));
}

// How good an image file name is: a whole or first-part .iso 2, a .cci 1, anything else (a split image's second part
// included) 0.
int RankImage(std::string_view name)
{
    if (EndsWith(name, ".2.iso") || EndsWith(name, ".2.cci"))
        return 0;
    if (EndsWith(name, ".iso"))
        return 2;
    if (EndsWith(name, ".cci"))
        return 1;
    return 0;
}

// The best image in folder (its full path), or empty when it holds none.
std::string BestImageIn(const std::string &folder)
{
    std::string best;
    int bestRank = 0;
    std::error_code error;
    for (const auto &entry : std::filesystem::directory_iterator(folder, error)) {
        std::string name = entry.path().filename().string();
        int rank = entry.is_regular_file(error) ? RankImage(name) : 0;
        if (rank > bestRank) {
            bestRank = rank;
            best = folder + "\\" + name;
        }
    }
    return best;
}

// What the nearest existing folder above path holds, so a wrong path in iso.txt can be put right.
void ShowNearestFolder(const std::string &path)
{
    std::error_code error;
    std::string folder = path;
    while (!folder.empty() && !std::filesystem::is_directory(folder, error)) {
        size_t separator = folder.rfind('\\');
        folder = separator == std::string::npos ? std::string() : folder.substr(0, separator);
    }
    if (folder.empty())
        return;
    Say("\n" + folder + " holds:");
    size_t shown = 0;
    for (const auto &entry : std::filesystem::directory_iterator(folder, error)) {
        if (shown++ == MOST_ENTRIES_SHOWN)
            break;
        std::string name = entry.path().filename().string();
        if (entry.is_directory(error))
            Say("  " + name + "\\");
        else
            Say("  " + name + "  (" + std::to_string(entry.file_size(error) >> 20) + " MB)");
    }
}

}  // namespace

int main()
{
    std::string mounted = xodk::console::storage::MountHardDiskDrives();
    std::string line = ReadSettingsLine();
    if (line == "none" || line == "NONE") {
        xodk::title::DiscImageResult result = xodk::title::UnmountDiscImage();
        Say(std::string("Unmounted (") + xodk::title::DescribeDiscImageResult(result) + "). Starting the dashboard...");
        xodk::title::LaunchDashboard(xodk::title::DashboardPage::MAIN);
    }
    // Its own folder is listed as D: (linked to it now) and mounted by its kernel path (which lasts past the reboot).
    std::string path = line.empty() ? std::string("D:") : line;
    std::error_code error;
    if (std::filesystem::is_directory(path + "\\", error)) {
        std::string image = BestImageIn(path);
        if (image.empty()) {
            Say("No .iso or .cci image in " + (line.empty() ? OwnFolder() : path));
            ShowForever();
        }
        path = line.empty() ? OwnFolder() + image.substr(path.size()) : image;
    } else if (!std::filesystem::is_regular_file(path, error)) {
        Say("Cannot find " + (line.empty() ? std::string("an image") : line) + " (hard disk drives: " + mounted + ")");
        ShowNearestFolder(path);
        ShowForever();
    }
    xodk::title::DiscImageResult result = xodk::title::MountDiscImage(path.c_str());
    if (result != xodk::title::DiscImageResult::SUCCESS) {
        Say("Image: " + path + "\n\n" + xodk::title::DescribeDiscImageResult(result) + ".");
        ShowForever();
    }
    // Started even when \Device\CdRom0\default.xbe cannot be opened yet: some kernels put the image in the drive's place
    // only at the reboot. An image without one ends in the kernel's own error screen.
    xodk::title::LaunchDisc();
}
