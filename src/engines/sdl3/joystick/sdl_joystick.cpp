// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2019 Lucas Eriksson
// SPDX-FileCopyrightText: 2025 Ryan Wendland
// SPDX-FileCopyrightText: 2026 XODK contributors

// SDL3's joystick driver for Xbox input devices, on the XID driver (<xodk/input/xid.hpp>). It takes the place of SDL's
// dummy joystick driver (SDL_DUMMY_JoystickDriver), so SDL's own sources stay unchanged. The hubs are walked every
// usb::GetHubPollInterval() ms from SDL's detection step, and the devices' connection events become SDL's joystick
// added and removed events (and gamepad events for the game controllers); an opened joystick follows its device by the
// device's unique ID, so a device that is pulled out is never touched again. The player index is the controller port.
//
// What SDL sees (Xbox_Input_Devices on https://xboxdevwiki.net for the reports):
// - Game controllers (the Duke, the Controller S, third-party pads, wheels, arcade sticks): a gamepad of type Xbox 360
//   (the same face buttons), with rumble (SDL_RumbleGamepad and the haptic driver). Joystick axes 0-5 are the sticks
//   and triggers; axes 6-11 the pressure of the analog A, B, X, Y, black and white buttons (0 to 255 as the trigger
//   range), whose gamepad buttons stay digital. Wheels and arcade sticks are SDL_JOYSTICK_TYPE_WHEEL and
//   SDL_JOYSTICK_TYPE_ARCADE_STICK: their vendor and product IDs are added to SDL's wheel and arcade stick lists
//   (SDL_HINT_JOYSTICK_WHEEL_DEVICES, SDL_HINT_JOYSTICK_ARCADESTICK_DEVICES) when they come.
// - The Steel Battalion controller: a joystick (no gamepad mapping) with its 39 buttons and 10 axes (STEEL_BATTALION_...
//   below); SDL_SendJoystickEffect sends its output report (the button lights).
// - The DVD remote's receiver: a joystick with one button per remote button (REMOTE_BUTTONS below). The remote sends
//   only presses, repeated while a button is held, so a button is released when its repeats stop. SDL's keyboard model
//   would need a key for each button and a keyboard device the joystick driver cannot drive between frames; a joystick
//   keeps the remote's buttons apart from a USB keyboard's and comes with the other input devices' hotplug.

#include "joystick/sdl_joystick.h"

#include <../src/joystick/SDL_sysjoystick.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_timer.h>
#include <cstring>
#include <iterator>
#include <xodk/input/usb.hpp>
#include <xodk/input/xid.hpp>

using namespace xodk::input;

// What the driver keeps for an opened joystick (SDL names the type).
struct joystick_hwdata {
    uint32_t uniqueId;
    Uint16 rumble[2];
    // The DVD remote: the button held (-1 none) and when its last report came.
    int remoteButton;
    Uint64 remoteReportTicks;
    // A game controller: the holds of its reports it has caught up with (heldReportsEnded below), and the controls held
    // on the pad that SDL is shown up until they are let go (CONTROL_... bits).
    uint32_t holdsCaughtUp;
    uint32_t swallowedControls;
};

namespace xodk::input::sdl {

namespace {

// --- Devices

// How SDL sees a device.
enum class Kind : uint8_t {
    GAME_CONTROLLER,
    STEEL_BATTALION,
    REMOTE,
};

// A device announced to SDL, by its XID unique ID and its SDL instance ID.
struct AnnouncedDevice {
    uint32_t uniqueId;
    SDL_JoystickID instanceId;
    Kind kind;
    char name[40];
};

// The devices SDL knows, in the order they came.
AnnouncedDevice announced[xid::MAX_DEVICES];
int announcedCount = 0;

bool hostStarted = false;
Uint64 lastHubPoll = 0;
// The holders (a bit for each ReportHolder) that take the game controllers' reports now, and how many holds have ended
// (each joystick catches up with the pad's state once after one).
uint32_t reportHolders = 0;
uint32_t heldReportsEnded = 0;

// The game controllers' gamepad mapping: the face buttons, Back and Start, the stick buttons, the white and black
// buttons as shoulders, the d-pad as a hat, the sticks and the triggers (the buttons by their SDL_GamepadButton values).
constexpr const char *GAMEPAD_MAPPING_FIELDS =
    "type:xbox360,a:b0,b:b1,back:b4,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,leftshoulder:b9,leftstick:b7,lefttrigger:a4,"
    "leftx:a0,lefty:a1,rightshoulder:b10,rightstick:b8,righttrigger:a5,rightx:a2,righty:a3,start:b6,x:b2,y:b3,";

bool IsAnnounceable(const xid::Device *device)
{
    return xid::GetClass(device) != xid::DeviceClass::UNKNOWN;
}

Kind KindOf(const xid::Device *device)
{
    switch (xid::GetClass(device)) {
    case xid::DeviceClass::STEEL_BATTALION:
        return Kind::STEEL_BATTALION;
    case xid::DeviceClass::DVD_REMOTE:
        return Kind::REMOTE;
    default:
        return Kind::GAME_CONTROLLER;
    }
}

const char *NameOfType(const xid::Device *device)
{
    switch (xid::GetType(device)) {
    case xid::DeviceType::DUKE:
        return "Xbox Controller";
    case xid::DeviceType::CONTROLLER_S:
        return "Xbox Controller S";
    case xid::DeviceType::WHEEL:
        return "Xbox Racing Wheel";
    case xid::DeviceType::ARCADE_STICK:
        return "Xbox Arcade Stick";
    case xid::DeviceType::STEEL_BATTALION:
        return "Steel Battalion Controller";
    case xid::DeviceType::DVD_REMOTE:
        return "Xbox DVD Remote";
    default:
        return KindOf(device) == Kind::GAME_CONTROLLER ? "Xbox Gamepad" : "Xbox Input Device";
    }
}

AnnouncedDevice *FindAnnounced(SDL_JoystickID instanceId)
{
    for (int index = 0; index < announcedCount; index++) {
        if (announced[index].instanceId == instanceId)
            return &announced[index];
    }
    return nullptr;
}

// The XID device of the index-th announced device, or null when it has gone.
xid::Device *DeviceAt(int index)
{
    if (index < 0 || index >= announcedCount)
        return nullptr;
    return xid::FindDevice(announced[index].uniqueId);
}

// Adds "0xVVVV/0xPPPP" to an SDL vendor and product list hint, so SDL's joystick type lookup finds the device.
void AddToDeviceList(const char *hint, uint16_t vendorId, uint16_t productId)
{
    char entry[16];
    SDL_snprintf(entry, sizeof(entry), "0x%04x/0x%04x", vendorId, productId);
    const char *current = SDL_GetHint(hint);
    if (current != nullptr && SDL_strcasestr(current, entry) != nullptr)
        return;
    char list[512];
    if (current != nullptr && current[0] != '\0')
        SDL_snprintf(list, sizeof(list), "%s,%s", current, entry);
    else
        SDL_strlcpy(list, entry, sizeof(list));
    SDL_SetHint(hint, list);
}

SDL_GUID GuidOf(const xid::Device *device)
{
    return SDL_CreateJoystickGUID(SDL_HARDWARE_BUS_USB, xid::GetVendorId(device), xid::GetProductId(device), 0, nullptr, NameOfType(device), 0, 0);
}

// Tells SDL a device came: its type lists and gamepad mapping first, so SDL's added events already see them.
void Announce(xid::Device *device)
{
    if (announcedCount >= static_cast<int>(xid::MAX_DEVICES) || !IsAnnounceable(device))
        return;
    for (int index = 0; index < announcedCount; index++) {
        if (announced[index].uniqueId == xid::GetUniqueId(device))
            return;
    }
    AnnouncedDevice &entry = announced[announcedCount];
    entry.uniqueId = xid::GetUniqueId(device);
    entry.instanceId = SDL_GetNextObjectID();
    entry.kind = KindOf(device);
    SDL_strlcpy(entry.name, NameOfType(device), sizeof(entry.name));
    xid::DeviceType type = xid::GetType(device);
    if (type == xid::DeviceType::WHEEL)
        AddToDeviceList(SDL_HINT_JOYSTICK_WHEEL_DEVICES, xid::GetVendorId(device), xid::GetProductId(device));
    if (type == xid::DeviceType::ARCADE_STICK)
        AddToDeviceList(SDL_HINT_JOYSTICK_ARCADESTICK_DEVICES, xid::GetVendorId(device), xid::GetProductId(device));
    // The mapping goes in by GUID before the device is counted: SDL sends a gamepad added event for every listed
    // joystick that a new mapping turns into a gamepad, and SDL_PrivateJoystickAdded sends its own, so a pad listed
    // already (the first of its kind, coming after SDL_Init) was announced twice.
    if (entry.kind == Kind::GAME_CONTROLLER) {
        char guid[33];
        SDL_GUIDToString(GuidOf(device), guid, sizeof(guid));
        char mapping[440];
        SDL_snprintf(mapping, sizeof(mapping), "%s,%s,%s", guid, entry.name, GAMEPAD_MAPPING_FIELDS);
        SDL_AddGamepadMapping(mapping);
    }
    announcedCount++;
    SDL_PrivateJoystickAdded(entry.instanceId);
}

void Withdraw(uint32_t uniqueId)
{
    for (int index = 0; index < announcedCount; index++) {
        if (announced[index].uniqueId != uniqueId)
            continue;
        SDL_JoystickID instanceId = announced[index].instanceId;
        announcedCount--;
        memmove(&announced[index], &announced[index + 1], (announcedCount - index) * sizeof(AnnouncedDevice));
        SDL_PrivateJoystickRemoved(instanceId);
        return;
    }
}

// --- Starting and finding devices

// Start-up walks the hubs until they have been quiet this long, so the devices plugged in are there when SDL_Init
// returns, and never longer than the cap. A walk that sets up a device blocks while it does (about 400 ms for each hub
// or pad in xemu, where a pad behind two hubs is ready after 1.3 s); with nothing plugged in, start-up takes the quiet
// time. A device that comes later is a joystick added event.
constexpr Uint64 STARTUP_QUIET_MS = 200;
constexpr Uint64 STARTUP_LIMIT_MS = 1500;

void WaitForEnumeration()
{
    Uint64 start = SDL_GetTicks();
    Uint64 lastChange = start;
    for (;;) {
        if (usb::PollHubs())
            lastChange = SDL_GetTicks();
        Uint64 now = SDL_GetTicks();
        if (now - lastChange >= STARTUP_QUIET_MS || now - start >= STARTUP_LIMIT_MS)
            return;
        SDL_Delay(1);
    }
}

bool Initialize()
{
    announcedCount = 0;
    if (!hostStarted) {
        usb::Start();
        xid::RegisterDriver();
        hostStarted = true;
        WaitForEnumeration();
    }
    // The devices there now are announced; the events queued before are stale.
    xid::ConnectionEvent stale;
    while (xid::NextConnectionEvent(&stale)) {
        // Discarded.
    }
    for (xid::Device *device = xid::FirstDevice(); device != nullptr; device = xid::NextDevice(device))
        Announce(device);
    lastHubPoll = SDL_GetTicks();
    return true;
}

int CountDevices()
{
    return announcedCount;
}

void Detect()
{
    uint32_t interval = usb::GetHubPollInterval();
    Uint64 now = SDL_GetTicks();
    if (interval != 0 && now - lastHubPoll >= interval) {
        (void)usb::PollHubs();
        lastHubPoll = now;
    }
    xid::ConnectionEvent event;
    while (xid::NextConnectionEvent(&event)) {
        if (!event.connected) {
            Withdraw(event.uniqueId);
            continue;
        }
        xid::Device *device = xid::FindDevice(event.uniqueId);
        if (device != nullptr)
            Announce(device);
    }
}

bool IsDevicePresent(Uint16 vendorId, Uint16 productId, Uint16, const char *)
{
    for (int index = 0; index < announcedCount; index++) {
        xid::Device *device = DeviceAt(index);
        if (device != nullptr && xid::GetVendorId(device) == vendorId && xid::GetProductId(device) == productId)
            return true;
    }
    return false;
}

// The controller port less one; -1 when the port cannot be told.
int GetPlayerIndex(int index)
{
    xid::Device *device = DeviceAt(index);
    if (device == nullptr)
        return -1;
    int port = xid::GetPort(device);
    return port > 0 ? port - 1 : -1;
}

const char *GetName(int index)
{
    if (index < 0 || index >= announcedCount)
        return nullptr;
    return announced[index].name;
}

const char *GetPath(int)
{
    return nullptr;
}

int GetSteamVirtualGamepadSlot(int)
{
    return -1;
}

void SetPlayerIndex(int, int)
{
    // The player index follows the controller port.
}

SDL_GUID GetGuid(int index)
{
    xid::Device *device = DeviceAt(index);
    if (device == nullptr) {
        SDL_GUID guid;
        SDL_zero(guid);
        return guid;
    }
    return GuidOf(device);
}

SDL_JoystickID GetInstanceId(int index)
{
    if (index < 0 || index >= announcedCount)
        return 0;
    return announced[index].instanceId;
}

// --- Opening

// The game controllers' joystick: the sticks and triggers, then the face buttons' pressures; the d-pad; A, B, X, Y,
// Back, Guide (absent), Start, the stick buttons, and the white and black buttons as shoulders.
constexpr int GAME_CONTROLLER_AXES = 12;
constexpr int GAME_CONTROLLER_BUTTONS = 11;

// The Steel Battalion controller's joystick: its buttons in report order, and its axes: aiming lever X and Y, rotation
// lever, sight change X and Y, left, middle and right pedals, tuner dial, gear lever.
constexpr int STEEL_BATTALION_BUTTONS = 39;
constexpr int STEEL_BATTALION_AXES = 10;

// The DVD remote's buttons, in joystick button order, by the low byte of their codes: up, down, left, right, select,
// back, menu, title, display, info, play, pause, stop, reverse, forward, skip -, skip +, and 0 to 9.
constexpr uint8_t REMOTE_BUTTONS[] = {
    0xA6, 0xA7, 0xA9, 0xA8, 0x0B, 0xD8, 0xF7, 0xE5, 0xD5, 0xC3, 0xEA, 0xE6, 0xE0, 0xE2,
    0xE3, 0xDD, 0xDF, 0xCF, 0xCE, 0xCD, 0xCC, 0xCB, 0xCA, 0xC9, 0xC8, 0xC7, 0xC6,
};

constexpr int REMOTE_BUTTON_COUNT = static_cast<int>(sizeof(REMOTE_BUTTONS) / sizeof(REMOTE_BUTTONS[0]));

bool Open(SDL_Joystick *joystick, int index)
{
    xid::Device *device = DeviceAt(index);
    if (device == nullptr)
        return SDL_SetError("The device has gone");
    auto *data = static_cast<joystick_hwdata *>(SDL_calloc(1, sizeof(joystick_hwdata)));
    if (data == nullptr)
        return false;
    data->uniqueId = xid::GetUniqueId(device);
    data->remoteButton = -1;
    data->holdsCaughtUp = heldReportsEnded;
    joystick->hwdata = data;
    joystick->guid = GuidOf(device);
    joystick->nballs = 0;
    switch (KindOf(device)) {
    case Kind::GAME_CONTROLLER:
        joystick->naxes = GAME_CONTROLLER_AXES;
        joystick->nhats = 1;
        joystick->nbuttons = GAME_CONTROLLER_BUTTONS;
        SDL_SetBooleanProperty(SDL_GetJoystickProperties(joystick), SDL_PROP_JOYSTICK_CAP_RUMBLE_BOOLEAN, true);
        break;
    case Kind::STEEL_BATTALION:
        joystick->naxes = STEEL_BATTALION_AXES;
        joystick->nhats = 0;
        joystick->nbuttons = STEEL_BATTALION_BUTTONS;
        break;
    case Kind::REMOTE:
        joystick->naxes = 0;
        joystick->nhats = 0;
        joystick->nbuttons = REMOTE_BUTTON_COUNT;
        break;
    }
    // Starts the device's input reads.
    uint8_t unused[xid::MAX_REPORT_BYTES];
    [[maybe_unused]] size_t length = xid::TakeReport(device, unused, sizeof(unused));
    return true;
}

// --- Output

bool Rumble(SDL_Joystick *joystick, Uint16 low, Uint16 high)
{
    xid::Device *device = xid::FindDevice(joystick->hwdata->uniqueId);
    if (device == nullptr)
        return SDL_SetError("The device has gone");
    if (KindOf(device) != Kind::GAME_CONTROLLER)
        return SDL_Unsupported();
    if (joystick->hwdata->rumble[0] == low && joystick->hwdata->rumble[1] == high)
        return true;
    xid::TransferResult result = xid::Rumble(device, low, high);
    if (result != xid::TransferResult::SUCCESS)
        return SDL_SetError("Rumble: %s", xid::DescribeTransferResult(result));
    joystick->hwdata->rumble[0] = low;
    joystick->hwdata->rumble[1] = high;
    return true;
}

bool RumbleTriggers(SDL_Joystick *, Uint16, Uint16)
{
    return SDL_Unsupported();
}

bool SetLed(SDL_Joystick *, Uint8, Uint8, Uint8)
{
    return SDL_Unsupported();
}

// An effect is an output report sent as it is (the Steel Battalion controller's lights, a pad's rumble report).
bool SendEffect(SDL_Joystick *joystick, const void *data, int size)
{
    xid::Device *device = xid::FindDevice(joystick->hwdata->uniqueId);
    if (device == nullptr)
        return SDL_SetError("The device has gone");
    if (size <= 0)
        return SDL_InvalidParamError("size");
    xid::TransferResult result = xid::Write(device, data, static_cast<size_t>(size));
    if (result != xid::TransferResult::SUCCESS)
        return SDL_SetError("Output report: %s", xid::DescribeTransferResult(result));
    return true;
}

bool SetSensorsEnabled(SDL_Joystick *, bool)
{
    return SDL_Unsupported();
}

// --- Input

// The input reports' first two bytes: report 0 and its length.
constexpr uint16_t GAMEPAD_REPORT_HEADER = 0x1400;
constexpr uint8_t STEEL_BATTALION_REPORT_LENGTH = 26;
constexpr uint8_t REMOTE_REPORT_LENGTH = 6;
// A remote button held repeats about every 64 ms; it is released when no repeat came for this long, and a report this
// long after the one before is a new press.
constexpr Uint64 REMOTE_RELEASE_MS = 150;
constexpr uint16_t REMOTE_NEW_PRESS_MS = 100;

// The Steel Battalion controller's input report (as Ryzee119's ogx360_t4 emulates it).
struct [[gnu::packed]] SteelBattalionReport {
    uint8_t reportId;
    uint8_t length;
    uint16_t buttons[3];
    uint16_t aimingX;      // 0 left to 0xFFFF right
    uint16_t aimingY;      // 0 top to 0xFFFF bottom
    int16_t rotationLever;
    int16_t sightChangeX;
    int16_t sightChangeY;
    uint16_t leftPedal;    // 0 up to 0xFF00 down
    uint16_t middlePedal;
    uint16_t rightPedal;
    int8_t tunerDial;      // 0 to 15, clockwise from 9 o'clock
    int8_t gearLever;      // R -2, N -1, gears 1 to 5
};

static_assert(sizeof(SteelBattalionReport) == STEEL_BATTALION_REPORT_LENGTH);

// A trigger or button pressure (0 to 255) as an SDL axis (-32768 to 32767).
Sint16 PressureAxis(uint8_t value)
{
    return static_cast<Sint16>(((value << 8) | value) - 32768);
}

// An unsigned 16-bit control (0 to 65535) as an SDL axis.
Sint16 UnsignedAxis(uint16_t value)
{
    return static_cast<Sint16>(static_cast<int32_t>(value) - 32768);
}

// Analog face buttons count as pressed above this.
constexpr uint8_t BUTTON_THRESHOLD = 0x20;

void SendGamepadReport(SDL_Joystick *joystick, const xid::GamepadReport &report)
{
    Uint64 timestamp = SDL_GetTicksNS();
    Uint8 hat = SDL_HAT_CENTERED;
    if ((report.buttons & xid::GAMEPAD_DPAD_UP) != 0)
        hat |= SDL_HAT_UP;
    if ((report.buttons & xid::GAMEPAD_DPAD_DOWN) != 0)
        hat |= SDL_HAT_DOWN;
    if ((report.buttons & xid::GAMEPAD_DPAD_LEFT) != 0)
        hat |= SDL_HAT_LEFT;
    if ((report.buttons & xid::GAMEPAD_DPAD_RIGHT) != 0)
        hat |= SDL_HAT_RIGHT;
    SDL_SendJoystickHat(timestamp, joystick, 0, hat);

    struct Button {
        SDL_GamepadButton button;
        bool pressed;
    };
    const Button buttons[] = {
        {SDL_GAMEPAD_BUTTON_SOUTH, report.a > BUTTON_THRESHOLD},
        {SDL_GAMEPAD_BUTTON_EAST, report.b > BUTTON_THRESHOLD},
        {SDL_GAMEPAD_BUTTON_WEST, report.x > BUTTON_THRESHOLD},
        {SDL_GAMEPAD_BUTTON_NORTH, report.y > BUTTON_THRESHOLD},
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, report.white > BUTTON_THRESHOLD},
        {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, report.black > BUTTON_THRESHOLD},
        {SDL_GAMEPAD_BUTTON_BACK, (report.buttons & xid::GAMEPAD_BACK) != 0},
        {SDL_GAMEPAD_BUTTON_START, (report.buttons & xid::GAMEPAD_START) != 0},
        {SDL_GAMEPAD_BUTTON_LEFT_STICK, (report.buttons & xid::GAMEPAD_LEFT_THUMB) != 0},
        {SDL_GAMEPAD_BUTTON_RIGHT_STICK, (report.buttons & xid::GAMEPAD_RIGHT_THUMB) != 0},
    };
    for (const Button &button : buttons)
        SDL_SendJoystickButton(timestamp, joystick, static_cast<Uint8>(button.button), button.pressed);

    SDL_SendJoystickAxis(timestamp, joystick, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, PressureAxis(report.leftTrigger));
    SDL_SendJoystickAxis(timestamp, joystick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, PressureAxis(report.rightTrigger));
    // SDL's Y axes point down; ~ flips them without overflowing at -32768.
    SDL_SendJoystickAxis(timestamp, joystick, SDL_GAMEPAD_AXIS_LEFTX, report.leftStickX);
    SDL_SendJoystickAxis(timestamp, joystick, SDL_GAMEPAD_AXIS_LEFTY, static_cast<Sint16>(~report.leftStickY));
    SDL_SendJoystickAxis(timestamp, joystick, SDL_GAMEPAD_AXIS_RIGHTX, report.rightStickX);
    SDL_SendJoystickAxis(timestamp, joystick, SDL_GAMEPAD_AXIS_RIGHTY, static_cast<Sint16>(~report.rightStickY));

    const uint8_t pressures[] = {report.a, report.b, report.x, report.y, report.black, report.white};
    for (int index = 0; index < static_cast<int>(sizeof(pressures)); index++)
        SDL_SendJoystickAxis(timestamp, joystick, static_cast<Uint8>(SDL_GAMEPAD_AXIS_COUNT + index), PressureAxis(pressures[index]));
}

// --- A game controller's controls after a hold (HoldGameControllerReports)

// A game controller's controls as bits, for the ones held on the pad and the ones SDL has held.
constexpr uint32_t CONTROL_A = 1 << 0;
constexpr uint32_t CONTROL_B = 1 << 1;
constexpr uint32_t CONTROL_X = 1 << 2;
constexpr uint32_t CONTROL_Y = 1 << 3;
constexpr uint32_t CONTROL_BLACK = 1 << 4;
constexpr uint32_t CONTROL_WHITE = 1 << 5;
constexpr uint32_t CONTROL_LEFT_TRIGGER = 1 << 6;
constexpr uint32_t CONTROL_RIGHT_TRIGGER = 1 << 7;
constexpr uint32_t CONTROL_LEFT_STICK = 1 << 8;   // pushed away from the centre
constexpr uint32_t CONTROL_RIGHT_STICK = 1 << 9;
constexpr uint32_t CONTROL_DIGITAL_SHIFT = 16;    // the report's digital buttons (xid::GAMEPAD_...) from bit 16 on

// A trigger counts as held above the analog buttons' threshold; a stick as pushed beyond this.
constexpr int STICK_PUSHED = 16000;

bool IsStickPushed(int16_t x, int16_t y)
{
    return x > STICK_PUSHED || x < -STICK_PUSHED || y > STICK_PUSHED || y < -STICK_PUSHED;
}

// The controls a report has held.
uint32_t HeldControlsOf(const xid::GamepadReport &report)
{
    uint32_t held = static_cast<uint32_t>(report.buttons) << CONTROL_DIGITAL_SHIFT;
    const uint8_t pressures[] = {report.a, report.b, report.x, report.y, report.black, report.white, report.leftTrigger, report.rightTrigger};
    for (int index = 0; index < static_cast<int>(sizeof(pressures)); index++) {
        if (pressures[index] > BUTTON_THRESHOLD)
            held |= 1u << index;
    }
    if (IsStickPushed(report.leftStickX, report.leftStickY))
        held |= CONTROL_LEFT_STICK;
    if (IsStickPushed(report.rightStickX, report.rightStickY))
        held |= CONTROL_RIGHT_STICK;
    return held;
}

// The controls SDL's joystick has held: the state SendGamepadReport gave it last.
uint32_t SdlHeldControlsOf(const SDL_Joystick *joystick)
{
    struct ButtonControl {
        SDL_GamepadButton button;
        uint32_t control;
    };
    constexpr ButtonControl BUTTONS[] = {
        {SDL_GAMEPAD_BUTTON_SOUTH, CONTROL_A},
        {SDL_GAMEPAD_BUTTON_EAST, CONTROL_B},
        {SDL_GAMEPAD_BUTTON_WEST, CONTROL_X},
        {SDL_GAMEPAD_BUTTON_NORTH, CONTROL_Y},
        {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, CONTROL_BLACK},
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, CONTROL_WHITE},
        {SDL_GAMEPAD_BUTTON_BACK, static_cast<uint32_t>(xid::GAMEPAD_BACK) << CONTROL_DIGITAL_SHIFT},
        {SDL_GAMEPAD_BUTTON_START, static_cast<uint32_t>(xid::GAMEPAD_START) << CONTROL_DIGITAL_SHIFT},
        {SDL_GAMEPAD_BUTTON_LEFT_STICK, static_cast<uint32_t>(xid::GAMEPAD_LEFT_THUMB) << CONTROL_DIGITAL_SHIFT},
        {SDL_GAMEPAD_BUTTON_RIGHT_STICK, static_cast<uint32_t>(xid::GAMEPAD_RIGHT_THUMB) << CONTROL_DIGITAL_SHIFT},
    };
    uint32_t held = 0;
    for (const ButtonControl &entry : BUTTONS) {
        if (joystick->buttons[entry.button])
            held |= entry.control;
    }
    Uint8 hat = joystick->hats[0];
    if ((hat & SDL_HAT_UP) != 0)
        held |= static_cast<uint32_t>(xid::GAMEPAD_DPAD_UP) << CONTROL_DIGITAL_SHIFT;
    if ((hat & SDL_HAT_DOWN) != 0)
        held |= static_cast<uint32_t>(xid::GAMEPAD_DPAD_DOWN) << CONTROL_DIGITAL_SHIFT;
    if ((hat & SDL_HAT_LEFT) != 0)
        held |= static_cast<uint32_t>(xid::GAMEPAD_DPAD_LEFT) << CONTROL_DIGITAL_SHIFT;
    if ((hat & SDL_HAT_RIGHT) != 0)
        held |= static_cast<uint32_t>(xid::GAMEPAD_DPAD_RIGHT) << CONTROL_DIGITAL_SHIFT;
    if (joystick->axes[SDL_GAMEPAD_AXIS_LEFT_TRIGGER].value > PressureAxis(BUTTON_THRESHOLD))
        held |= CONTROL_LEFT_TRIGGER;
    if (joystick->axes[SDL_GAMEPAD_AXIS_RIGHT_TRIGGER].value > PressureAxis(BUTTON_THRESHOLD))
        held |= CONTROL_RIGHT_TRIGGER;
    // SDL's Y axes are the report's flipped (SendGamepadReport); either sign counts as pushed.
    if (IsStickPushed(joystick->axes[SDL_GAMEPAD_AXIS_LEFTX].value, joystick->axes[SDL_GAMEPAD_AXIS_LEFTY].value))
        held |= CONTROL_LEFT_STICK;
    if (IsStickPushed(joystick->axes[SDL_GAMEPAD_AXIS_RIGHTX].value, joystick->axes[SDL_GAMEPAD_AXIS_RIGHTY].value))
        held |= CONTROL_RIGHT_STICK;
    return held;
}

// The report with controls let go: their buttons up, their pressures 0, their sticks centred.
xid::GamepadReport WithoutControls(xid::GamepadReport report, uint32_t controls)
{
    report.buttons = static_cast<uint16_t>(report.buttons & ~(controls >> CONTROL_DIGITAL_SHIFT));
    uint8_t *pressures[] = {&report.a, &report.b, &report.x, &report.y, &report.black, &report.white, &report.leftTrigger, &report.rightTrigger};
    for (int index = 0; index < static_cast<int>(std::size(pressures)); index++) {
        if ((controls & (1u << index)) != 0)
            *pressures[index] = 0;
    }
    if ((controls & CONTROL_LEFT_STICK) != 0) {
        report.leftStickX = 0;
        report.leftStickY = 0;
    }
    if ((controls & CONTROL_RIGHT_STICK) != 0) {
        report.rightStickX = 0;
        report.rightStickY = 0;
    }
    return report;
}

// Hands a game controller's report to SDL. The first report after a hold ended takes the controls held on the pad that
// SDL has up as swallowed; a swallowed control stays up for SDL until the pad lets it go.
void SendGameControllerReport(SDL_Joystick *joystick, const xid::GamepadReport &report)
{
    joystick_hwdata &data = *joystick->hwdata;
    uint32_t held = HeldControlsOf(report);
    if (data.holdsCaughtUp != heldReportsEnded) {
        data.swallowedControls = held & ~SdlHeldControlsOf(joystick);
        data.holdsCaughtUp = heldReportsEnded;
    }
    data.swallowedControls &= held;
    SendGamepadReport(joystick, WithoutControls(report, data.swallowedControls));
}

void SendSteelBattalionReport(SDL_Joystick *joystick, const SteelBattalionReport &report)
{
    Uint64 timestamp = SDL_GetTicksNS();
    for (int button = 0; button < STEEL_BATTALION_BUTTONS; button++) {
        bool pressed = (report.buttons[button / 16] & (1u << (button % 16))) != 0;
        SDL_SendJoystickButton(timestamp, joystick, static_cast<Uint8>(button), pressed);
    }
    const Sint16 axes[STEEL_BATTALION_AXES] = {
        UnsignedAxis(report.aimingX),
        UnsignedAxis(report.aimingY),
        report.rotationLever,
        report.sightChangeX,
        report.sightChangeY,
        UnsignedAxis(report.leftPedal),
        UnsignedAxis(report.middlePedal),
        UnsignedAxis(report.rightPedal),
        static_cast<Sint16>(SDL_clamp(report.tunerDial, 0, 15) * 65535 / 15 - 32768),
        // The gear lever's position (R -2, N -1, gears 1 to 5) times 4096.
        static_cast<Sint16>(report.gearLever * 4096),
    };
    for (int axis = 0; axis < STEEL_BATTALION_AXES; axis++)
        SDL_SendJoystickAxis(timestamp, joystick, static_cast<Uint8>(axis), axes[axis]);
}

int RemoteButtonOf(uint16_t code)
{
    for (int index = 0; index < REMOTE_BUTTON_COUNT; index++) {
        if (REMOTE_BUTTONS[index] == (code & 0xFF))
            return index;
    }
    return -1;
}

void SetRemoteButton(SDL_Joystick *joystick, int button)
{
    joystick_hwdata &data = *joystick->hwdata;
    if (data.remoteButton == button)
        return;
    Uint64 timestamp = SDL_GetTicksNS();
    if (data.remoteButton >= 0)
        SDL_SendJoystickButton(timestamp, joystick, static_cast<Uint8>(data.remoteButton), false);
    if (button >= 0)
        SDL_SendJoystickButton(timestamp, joystick, static_cast<Uint8>(button), true);
    data.remoteButton = button;
}

void UpdateRemote(SDL_Joystick *joystick, const uint8_t *data, size_t length)
{
    joystick_hwdata &state = *joystick->hwdata;
    Uint64 now = SDL_GetTicks();
    if (length >= sizeof(xid::RemoteReport) && data[1] == REMOTE_REPORT_LENGTH) {
        xid::RemoteReport report;
        memcpy(&report, data, sizeof(report));
        // A press after a pause is a new one, even of the button held.
        if (report.millisecondsSincePrevious >= REMOTE_NEW_PRESS_MS)
            SetRemoteButton(joystick, -1);
        SetRemoteButton(joystick, RemoteButtonOf(report.buttonCode));
        state.remoteReportTicks = now;
        return;
    }
    if (state.remoteButton >= 0 && now - state.remoteReportTicks >= REMOTE_RELEASE_MS)
        SetRemoteButton(joystick, -1);
}

void Update(SDL_Joystick *joystick)
{
    xid::Device *device = xid::FindDevice(joystick->hwdata->uniqueId);
    if (device == nullptr || (reportHolders != 0 && KindOf(device) == Kind::GAME_CONTROLLER))
        return;
    uint8_t data[xid::MAX_REPORT_BYTES];
    size_t length = xid::TakeReport(device, data, sizeof(data));
    switch (KindOf(device)) {
    case Kind::GAME_CONTROLLER: {
        // After a hold the pad's newest report is its state, though the holder took it.
        if (length == 0 && joystick->hwdata->holdsCaughtUp != heldReportsEnded)
            length = xid::PeekReport(device, data, sizeof(data));
        uint16_t header = 0;
        if (length >= sizeof(xid::GamepadReport))
            memcpy(&header, data, sizeof(header));
        if (header != GAMEPAD_REPORT_HEADER)
            return;
        xid::GamepadReport report;
        memcpy(&report, data, sizeof(report));
        SendGameControllerReport(joystick, report);
        break;
    }
    case Kind::STEEL_BATTALION: {
        if (length < sizeof(SteelBattalionReport) || data[1] != STEEL_BATTALION_REPORT_LENGTH)
            return;
        SteelBattalionReport report;
        memcpy(&report, data, sizeof(report));
        SendSteelBattalionReport(joystick, report);
        break;
    }
    case Kind::REMOTE:
        UpdateRemote(joystick, data, length);
        break;
    }
}

void Close(SDL_Joystick *joystick)
{
    if (joystick->hwdata == nullptr)
        return;
    xid::Device *device = xid::FindDevice(joystick->hwdata->uniqueId);
    if (device != nullptr && KindOf(device) == Kind::GAME_CONTROLLER) {
        [[maybe_unused]] xid::TransferResult stopped = xid::Rumble(device, 0, 0);
    }
    SDL_free(joystick->hwdata);
    joystick->hwdata = nullptr;
}

// The USB host keeps running: the title may use it for more than SDL's joysticks.
void Quit()
{
    announcedCount = 0;
}

bool GetGamepadMapping(int, SDL_GamepadMapping *)
{
    return false;
}

}  // namespace

// --- For the haptic driver

int CountRumbleJoysticks()
{
    int count = 0;
    for (int index = 0; index < announcedCount; index++) {
        if (announced[index].kind == Kind::GAME_CONTROLLER)
            count++;
    }
    return count;
}

SDL_JoystickID RumbleJoystickAt(int index)
{
    for (int entry = 0; entry < announcedCount; entry++) {
        if (announced[entry].kind != Kind::GAME_CONTROLLER)
            continue;
        if (index == 0)
            return announced[entry].instanceId;
        index--;
    }
    return 0;
}

bool CanRumble(SDL_JoystickID instanceId)
{
    const AnnouncedDevice *device = FindAnnounced(instanceId);
    return device != nullptr && device->kind == Kind::GAME_CONTROLLER;
}

const char *NameOf(SDL_JoystickID instanceId)
{
    const AnnouncedDevice *device = FindAnnounced(instanceId);
    return device != nullptr ? device->name : nullptr;
}

void HoldGameControllerReports(ReportHolder holder, bool hold)
{
    uint32_t bit = 1u << static_cast<uint32_t>(holder);
    uint32_t before = reportHolders;
    reportHolders = hold ? reportHolders | bit : reportHolders & ~bit;
    if (before != 0 && reportHolders == 0)
        heldReportsEnded++;
}

}  // namespace xodk::input::sdl

extern "C" SDL_JoystickDriver SDL_DUMMY_JoystickDriver = {
    .Init = xodk::input::sdl::Initialize,
    .GetCount = xodk::input::sdl::CountDevices,
    .Detect = xodk::input::sdl::Detect,
    .IsDevicePresent = xodk::input::sdl::IsDevicePresent,
    .GetDeviceName = xodk::input::sdl::GetName,
    .GetDevicePath = xodk::input::sdl::GetPath,
    .GetDeviceSteamVirtualGamepadSlot = xodk::input::sdl::GetSteamVirtualGamepadSlot,
    .GetDevicePlayerIndex = xodk::input::sdl::GetPlayerIndex,
    .SetDevicePlayerIndex = xodk::input::sdl::SetPlayerIndex,
    .GetDeviceGUID = xodk::input::sdl::GetGuid,
    .GetDeviceInstanceID = xodk::input::sdl::GetInstanceId,
    .Open = xodk::input::sdl::Open,
    .Rumble = xodk::input::sdl::Rumble,
    .RumbleTriggers = xodk::input::sdl::RumbleTriggers,
    .SetLED = xodk::input::sdl::SetLed,
    .SendEffect = xodk::input::sdl::SendEffect,
    .SetSensorsEnabled = xodk::input::sdl::SetSensorsEnabled,
    .Update = xodk::input::sdl::Update,
    .Close = xodk::input::sdl::Close,
    .Quit = xodk::input::sdl::Quit,
    .GetGamepadMapping = xodk::input::sdl::GetGamepadMapping,
};
