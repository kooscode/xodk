// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Console info: what the console reports about itself and about the running title. The dashboard's language, the
// region the console was made for, its video standard, the locale they make and the time zone's names
// (xodk::console::settings); the date and time in the console's time zone and its offset from UTC (SDL's clock); the
// memory, in all and free (xodk::runtime::memory); the AV pack (xodk::graphics::video) and video mode (SDL's display);
// the hard disk's free space (xodk::console::storage), the kernel's version, the CPU's use and the temperatures (xodk::console::system); the network
// settings the dashboard saved (xodk::network::LoadNetworkSettings), and, after X starts the network, the addresses it
// got; the title's own ID, name, image path and how it was started (xodk::title). Leaving the title: Y goes back to the
// dashboard, B reboots the console (both ask first). BACK ends the title.

#include <SDL3/SDL.h>
#include <array>
#include <cstdint>
#include <optional>
#include <xodk.hpp>
#include <string>
#include <vector>

using namespace xodk;

namespace {

constexpr int WIDTH = 640;
constexpr int HEIGHT = 480;

// --- Names for the console's values

const char *DescribeLaunch(title::LaunchKind kind)
{
    switch (kind) {
    case title::LaunchKind::BY_TITLE:
        return "by another title";
    case title::LaunchKind::BY_DASHBOARD:
        return "by the dashboard or at boot";
    default:
        return "unknown";
    }
}

std::string Format(const char *format, auto... values)
{
    char line[160];
    SDL_snprintf(line, sizeof(line), format, values...);
    return line;
}

std::string Megabytes(uint64_t bytes)
{
    return Format("%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
}

// --- The report

// The title: its ID (the saves' folder name), its name (UTF-16 in the image), where it was loaded from, how it started.
void AddTitle(std::vector<std::string> &lines)
{
    std::u16string name16 = title::GetTitleName();
    char *name = SDL_iconv_string("UTF-8", "UTF-16LE", reinterpret_cast<const char *>(name16.data()), name16.size() * sizeof(char16_t));
    char imagePath[260] = "unknown";
    if (!title::GetImagePath(imagePath, sizeof(imagePath)))
        SDL_strlcpy(imagePath, "too long", sizeof(imagePath));
    const uint8_t *launchData = nullptr;
    lines.push_back(Format("Title      %08X \"%s\", started %s", title::GetTitleId(), name != nullptr ? name : "?",
                           DescribeLaunch(title::GetLaunchData(&launchData))));
    lines.push_back(Format("Image      %s", imagePath));
    SDL_free(name);
}

void AddSettings(std::vector<std::string> &lines)
{
    lines.push_back(Format("Language   %s, locale %s", console::settings::DescribeLanguage(console::settings::GetLanguage()),
                           console::settings::GetLocaleName()));
    lines.push_back(Format("Region     %s, video standard %s", console::settings::DescribeGameRegion(console::settings::GetGameRegion()),
                           console::settings::DescribeTvStandard(console::settings::GetTvStandard())));
}

// The local date and time, the zone's names and offset from UTC, and the date order the locale uses.
void AddClock(std::vector<std::string> &lines)
{
    SDL_Time now = 0;
    SDL_DateTime local{};
    if (!SDL_GetCurrentTime(&now) || !SDL_TimeToDateTime(now, &local, true)) {
        lines.push_back(Format("Clock      %s", SDL_GetError()));
        return;
    }
    SDL_DateFormat dateFormat = SDL_DATE_FORMAT_YYYYMMDD;
    SDL_TimeFormat timeFormat = SDL_TIME_FORMAT_24HR;
    SDL_GetDateTimeLocalePreferences(&dateFormat, &timeFormat);
    const char *order = dateFormat == SDL_DATE_FORMAT_MMDDYYYY ? "month first" : dateFormat == SDL_DATE_FORMAT_DDMMYYYY ? "day first" : "year first";
    int offsetMinutes = local.utc_offset / 60;
    lines.push_back(Format("Date       %04d-%02d-%02d %02d:%02d:%02d, UTC%c%02d:%02d (%s, %s clock)", local.year, local.month, local.day, local.hour,
                           local.minute, local.second, offsetMinutes < 0 ? '-' : '+', SDL_abs(offsetMinutes) / 60, SDL_abs(offsetMinutes) % 60, order,
                           timeFormat == SDL_TIME_FORMAT_12HR ? "12-hour" : "24-hour"));
    std::optional<console::settings::TimeZone> zone = console::settings::GetTimeZone();
    if (!zone)
        lines.push_back("Time zone  could not be read");
    else if (zone->daylightSaving)
        lines.push_back(Format("Time zone  %s, %s in summer", zone->standardName, zone->daylightName));
    else
        lines.push_back(Format("Time zone  %s, no daylight saving", zone->standardName));
}

// The space of E:, the hard disk's data partition, mapped first when the title started without it (from the disc).
std::optional<console::storage::DriveSpace> UserDriveSpace()
{
    if (!console::storage::IsDriveMounted('E') && !console::storage::MountDrive('E', "\\Device\\Harddisk0\\Partition1\\"))
        return std::nullopt;
    return console::storage::GetDriveSpace("E:");
}

// The CPU's use since the last report (a second ago) and the temperatures.
void AddProcessor(std::vector<std::string> &lines)
{
    static console::system::ProcessorTimes previous = console::system::GetProcessorTimes();
    console::system::ProcessorTimes now = console::system::GetProcessorTimes();
    float use = console::system::GetProcessorUse(previous, now);
    previous = now;
    std::optional<console::system::Temperatures> temperatures = console::system::GetTemperatures();
    if (temperatures)
        lines.push_back(Format("CPU        %.0f%% busy, %d C; board %d C", use, temperatures->cpu, temperatures->board));
    else
        lines.push_back(Format("CPU        %.0f%% busy; the temperature sensor did not answer", use));
}

void AddMemoryAndVideo(std::vector<std::string> &lines)
{
    lines.push_back(Format("Memory     %s in all, %s free", Megabytes(runtime::memory::GetTotalMemoryBytes()).c_str(),
                           Megabytes(runtime::memory::GetAvailableMemoryBytes()).c_str()));
    SDL_PropertiesID display = SDL_GetDisplayProperties(SDL_GetPrimaryDisplay());
    const SDL_DisplayMode *mode = SDL_GetCurrentDisplayMode(SDL_GetPrimaryDisplay());
    lines.push_back(Format("Video      AV pack %s, %d x %d, widescreen %s", graphics::video::DescribeAvPack(graphics::video::GetAvPack()),
                           mode != nullptr ? mode->w : 0, mode != nullptr ? mode->h : 0,
                           SDL_GetBooleanProperty(display, "XODK.display.widescreen", false) ? "on" : "off"));
    std::optional<console::storage::DriveSpace> space = UserDriveSpace();
    if (space)
        lines.push_back(Format("Hard disk  E: %s free of %s", Megabytes(space->freeBytes).c_str(), Megabytes(space->totalBytes).c_str()));
    else
        lines.push_back("Hard disk  E: could not be read");
    lines.push_back(Format("Kernel     %s", console::system::FormatKernelVersion(console::system::GetKernelVersion()).c_str()));
    AddProcessor(lines);
}

// What the dashboard saved, then what the running network has.
void AddNetwork(std::vector<std::string> &lines)
{
    network::NetworkSettings saved{};
    if (!network::LoadNetworkSettings(&saved)) {
        lines.push_back("Network    the settings could not be read");
    } else {
        bool manual = (saved.flags & network::SETTINGS_MANUAL_ADDRESS) != 0;
        lines.push_back(Format("Network    saved: %s address%s", manual ? "manual" : "DHCP",
                               manual ? (" " + network::FormatAddress(saved.manual.address)).c_str() : ""));
    }
    if (!network::IsStarted()) {
        lines.push_back("           not started (X starts it)");
        return;
    }
    network::InterfaceAddresses addresses = network::GetAddresses();
    lines.push_back(Format("           address %s, mask %s, gateway %s", network::FormatAddress(addresses.address).c_str(),
                           network::FormatAddress(addresses.subnetMask).c_str(), network::FormatAddress(addresses.gateway).c_str()));
    const std::array<uint8_t, 6> &mac = addresses.macAddress;
    lines.push_back(Format("           DNS %s, MAC %02X:%02X:%02X:%02X:%02X:%02X, cable %s", network::FormatAddress(addresses.primaryDns).c_str(), mac[0],
                           mac[1], mac[2], mac[3], mac[4], mac[5], addresses.linkUp ? "in" : "out"));
}

std::vector<std::string> Report(const std::string &status)
{
    std::vector<std::string> lines;
    AddTitle(lines);
    AddSettings(lines);
    AddClock(lines);
    AddMemoryAndVideo(lines);
    AddNetwork(lines);
    lines.push_back("");
    lines.push_back(status);
    return lines;
}

// --- The screen

void Draw(SDL_Renderer *renderer, const std::vector<std::string> &lines)
{
    SDL_SetRenderDrawColor(renderer, 14, 26, 30, 255);
    SDL_RenderClear(renderer);
    SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
    SDL_SetRenderScale(renderer, 2.0f, 2.0f);
    SDL_RenderDebugText(renderer, 12, 10, "XODK console info");
    SDL_SetRenderScale(renderer, 1.0f, 1.0f);
    SDL_SetRenderDrawColor(renderer, 200, 230, 220, 255);
    for (size_t index = 0; index < lines.size(); index++)
        SDL_RenderDebugText(renderer, 24, 60 + 18.0f * static_cast<float>(index), lines[index].c_str());
    SDL_SetRenderDrawColor(renderer, 130, 160, 160, 255);
    SDL_RenderDebugText(renderer, 24, 440, "X: start network   Y: dashboard   B: reboot   BACK: end");
    SDL_RenderPresent(renderer);
}

// Asks question with Yes and No; true for Yes.
bool Confirm(const char *question)
{
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "No"},
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Yes"},
    };
    SDL_MessageBoxData box{SDL_MESSAGEBOX_INFORMATION, nullptr, "Console Info", question, 2, buttons, nullptr};
    int chosen = 0;
    bool answered = SDL_ShowMessageBox(&box, &chosen);
    return answered && chosen == 1;
}

// Starts the network with the dashboard's settings (DHCP waits up to 10 seconds); returns what happened.
std::string StartNetwork(SDL_Renderer *renderer)
{
    if (network::IsStarted())
        return "The network runs already";
    Draw(renderer, {"Starting the network (DHCP waits up to 10 seconds)..."});
    network::InitializeResult started = network::Initialize(nullptr);
    if (started == network::InitializeResult::SUCCESS)
        return "The network has started";
    return std::string("The network did not start: ") + network::DescribeInitializeResult(started);
}

// Shows what failed and its reason in a message box (answered with A), or on the debug screen without SDL's video.
int Fail(const char *what)
{
    std::string message = what;
    if (*SDL_GetError() != '\0')
        message += std::string(": ") + SDL_GetError();
    SDL_Log("console_info: %s", message.c_str());
    if (!SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Console Info", message.c_str(), nullptr) &&
        graphics::video::SetMode(WIDTH, HEIGHT, 32, graphics::video::DEFAULT_REFRESH_HZ)) {
        debug::screen::Print("%s\n", message.c_str());
        SDL_Delay(10000);
    }
    SDL_Quit();
    return 1;
}

}  // namespace

int main()
{
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD))
        return Fail("SDL_Init");
    SDL_Window *window = nullptr;
    SDL_Renderer *renderer = nullptr;
    if (!SDL_CreateWindowAndRenderer("Console Info", WIDTH, HEIGHT, 0, &window, &renderer))
        return Fail("Window or renderer");
    SDL_SetRenderVSync(renderer, 1);

    std::string status = "Ready";
    std::vector<std::string> report;
    Uint64 nextReport = 0;
    bool running = true;
    while (running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT)
                running = false;
            else if (event.type == SDL_EVENT_GAMEPAD_ADDED)
                SDL_OpenGamepad(event.gdevice.which);
            if (event.type != SDL_EVENT_GAMEPAD_BUTTON_DOWN)
                continue;
            nextReport = 0;
            if (event.gbutton.button == SDL_GAMEPAD_BUTTON_WEST)
                status = StartNetwork(renderer);
            else if (event.gbutton.button == SDL_GAMEPAD_BUTTON_NORTH && Confirm("Go back to the dashboard?"))
                title::LaunchDashboard(title::DashboardPage::MAIN);
            else if (event.gbutton.button == SDL_GAMEPAD_BUTTON_EAST && Confirm("Reboot the console?"))
                title::Reboot();
            else if (event.gbutton.button == SDL_GAMEPAD_BUTTON_BACK)
                running = false;
        }
        // The report is made again each second, so the clock, the free memory and the free space stay current (the
        // settings are read from the EEPROM and the hard disk each time).
        if (SDL_GetTicks() >= nextReport) {
            report = Report(status);
            nextReport = SDL_GetTicks() + 1000;
        }
        Draw(renderer, report);
    }
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
