// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Gamepad button events (gamepad.hpp): each game controller's buttons held, compared with what they were the last time a
// report came.

#include <xodk/input/gamepad.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <deque>
#include <thread>
#include <xodk/input/usb.hpp>
#include <xodk/input/xid.hpp>
#include <xodk/title/title.hpp>

namespace xodk::input::gamepad {

namespace {

using Clock = std::chrono::steady_clock;

// An analog button counts as held above this (as SDL's gamepads take it); a trigger and a stick beyond half way.
constexpr uint8_t BUTTON_THRESHOLD = 0x20;
constexpr uint8_t TRIGGER_THRESHOLD = 0x7F;
constexpr int16_t STICK_THRESHOLD = 16384;
// In place of a controller port: the pads on every port.
constexpr int ANY_PORT = -1;
// Start-up walks the hubs until they have been quiet this long, but not before the ports have had time to report what
// is plugged in (about 0.5 s on a console; a pad is set up by 1.4 s), and never longer than the cap, as SDL's joystick
// driver does: a pad found later is set up by a walk in ReadPads, which stalls the title's frames for 0.3 to 0.5 s.
constexpr auto STARTUP_QUIET = std::chrono::milliseconds(200);
constexpr auto STARTUP_SHORTEST = std::chrono::milliseconds(700);
constexpr auto STARTUP_LIMIT = std::chrono::milliseconds(2000);

static_assert(BUTTON_COUNT == static_cast<int>(Button::LEFT_STICK_RIGHT) + 1 && BUTTON_COUNT <= 32);

struct Held {
    uint32_t uniqueId = 0;
    int port = 0;
    uint32_t buttons = 0;  // a bit per Button
};

bool started = false;
Clock::time_point lastHubPoll;
std::array<Held, xid::MAX_DEVICES> held{};
std::deque<ButtonEvent> events;

// The repeat of a held direction (SetRepeat): its delay and interval (0: none), and the direction held last.
struct Repeat {
    std::chrono::milliseconds delay{0};
    std::chrono::milliseconds interval{0};
    bool held = false;
    Button button = Button::DPAD_UP;
    int port = 0;
    Clock::time_point next;
};

Repeat repeat;

bool IsDirection(Button button)
{
    switch (button) {
    case Button::DPAD_UP:
    case Button::DPAD_DOWN:
    case Button::DPAD_LEFT:
    case Button::DPAD_RIGHT:
    case Button::LEFT_STICK_UP:
    case Button::LEFT_STICK_DOWN:
    case Button::LEFT_STICK_LEFT:
    case Button::LEFT_STICK_RIGHT:
        return true;
    default:
        return false;
    }
}

uint32_t BitOf(Button button)
{
    return 1u << static_cast<uint32_t>(button);
}

uint32_t HeldButtonsOf(const xid::GamepadReport &report)
{
    uint32_t buttons = 0;
    auto hold = [&buttons](Button button, bool down) {
        if (down)
            buttons |= BitOf(button);
    };
    hold(Button::A, report.a > BUTTON_THRESHOLD);
    hold(Button::B, report.b > BUTTON_THRESHOLD);
    hold(Button::X, report.x > BUTTON_THRESHOLD);
    hold(Button::Y, report.y > BUTTON_THRESHOLD);
    hold(Button::BLACK, report.black > BUTTON_THRESHOLD);
    hold(Button::WHITE, report.white > BUTTON_THRESHOLD);
    hold(Button::BACK, (report.buttons & xid::GAMEPAD_BACK) != 0);
    hold(Button::START, (report.buttons & xid::GAMEPAD_START) != 0);
    hold(Button::DPAD_UP, (report.buttons & xid::GAMEPAD_DPAD_UP) != 0);
    hold(Button::DPAD_DOWN, (report.buttons & xid::GAMEPAD_DPAD_DOWN) != 0);
    hold(Button::DPAD_LEFT, (report.buttons & xid::GAMEPAD_DPAD_LEFT) != 0);
    hold(Button::DPAD_RIGHT, (report.buttons & xid::GAMEPAD_DPAD_RIGHT) != 0);
    hold(Button::LEFT_TRIGGER, report.leftTrigger > TRIGGER_THRESHOLD);
    hold(Button::RIGHT_TRIGGER, report.rightTrigger > TRIGGER_THRESHOLD);
    hold(Button::LEFT_THUMB, (report.buttons & xid::GAMEPAD_LEFT_THUMB) != 0);
    hold(Button::RIGHT_THUMB, (report.buttons & xid::GAMEPAD_RIGHT_THUMB) != 0);
    hold(Button::LEFT_STICK_UP, report.leftStickY > STICK_THRESHOLD);
    hold(Button::LEFT_STICK_DOWN, report.leftStickY < -STICK_THRESHOLD);
    hold(Button::LEFT_STICK_LEFT, report.leftStickX < -STICK_THRESHOLD);
    hold(Button::LEFT_STICK_RIGHT, report.leftStickX > STICK_THRESHOLD);
    return buttons;
}

// The held buttons kept for the device with uniqueId at port (a free slot when it has none yet).
Held *HeldOf(uint32_t uniqueId, int port)
{
    Held *free = nullptr;
    for (Held &slot : held) {
        if (slot.uniqueId == uniqueId)
            return &slot;
        if (slot.uniqueId == 0 && free == nullptr)
            free = &slot;
    }
    if (free != nullptr)
        *free = Held{uniqueId, port, 0};
    return free;
}

// Queues the presses and releases between what was held and what is.
void Compare(Held *slot, uint32_t buttons)
{
    for (int index = 0; index < BUTTON_COUNT; index++) {
        auto button = static_cast<Button>(index);
        bool was = (slot->buttons & BitOf(button)) != 0;
        bool is = (buttons & BitOf(button)) != 0;
        if (was == is)
            continue;
        events.push_back(ButtonEvent{button, is, slot->port});
        // The direction pressed last repeats while it is held.
        if (is && IsDirection(button))
            repeat = Repeat{repeat.delay, repeat.interval, true, button, slot->port, Clock::now() + repeat.delay};
        else if (!is && repeat.held && repeat.button == button && repeat.port == slot->port)
            repeat.held = false;
    }
    slot->buttons = buttons;
}

void ReadPads()
{
    uint32_t interval = usb::GetHubPollInterval();
    Clock::time_point now = Clock::now();
    if (interval != 0 && now - lastHubPoll >= std::chrono::milliseconds(interval)) {
        static_cast<void>(usb::PollHubs());
        lastHubPoll = now;
    }
    xid::ConnectionEvent connection;
    while (xid::NextConnectionEvent(&connection)) {
        if (connection.connected)
            continue;
        // A pad pulled out lets go of what it held.
        for (Held &slot : held) {
            if (slot.uniqueId == connection.uniqueId) {
                Compare(&slot, 0);
                slot = Held{};
            }
        }
    }
    for (xid::Device *device = xid::FirstDevice(); device != nullptr; device = xid::NextDevice(device)) {
        if (xid::GetClass(device) != xid::DeviceClass::GAME_CONTROLLER)
            continue;
        xid::GamepadReport report{};
        if (xid::TakeReport(device, &report, sizeof(report)) < sizeof(report))
            continue;
        Held *slot = HeldOf(xid::GetUniqueId(device), xid::GetPort(device));
        if (slot != nullptr)
            Compare(slot, HeldButtonsOf(report));
    }
}

// The buttons the newest reports of the pads on port hold (ANY_PORT: of every pad).
uint32_t ReadHeldButtons(int port)
{
    if (!started)
        return 0;
    uint32_t buttons = 0;
    for (xid::Device *device = xid::FirstDevice(); device != nullptr; device = xid::NextDevice(device)) {
        if (xid::GetClass(device) != xid::DeviceClass::GAME_CONTROLLER || (port != ANY_PORT && xid::GetPort(device) != port))
            continue;
        // Looked at, not taken: the events still see the report.
        xid::GamepadReport report{};
        if (xid::PeekReport(device, &report, sizeof(report)) >= sizeof(report))
            buttons |= HeldButtonsOf(report);
    }
    return buttons;
}

}  // namespace

void Start(bool waitForPads)
{
    if (started)
        return;
    usb::Start();
    xid::RegisterDriver();
    started = true;
    // Launching another title or rebooting stops the USB host first.
    title::AddExitStep(&Stop);
    Clock::time_point start = Clock::now();
    Clock::time_point lastChange = start;
    for (; waitForPads;) {
        if (usb::PollHubs())
            lastChange = Clock::now();
        Clock::time_point now = Clock::now();
        bool settled = now - lastChange >= STARTUP_QUIET && now - start >= STARTUP_SHORTEST;
        if (settled || now - start >= STARTUP_LIMIT)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    lastHubPoll = Clock::now();
}

void Stop()
{
    if (!started)
        return;
    usb::Stop();
    held = {};
    events.clear();
    repeat.held = false;
    started = false;
}

bool NextButtonEvent(ButtonEvent *event)
{
    if (!started)
        return false;
    if (events.empty())
        ReadPads();
    if (events.empty() && repeat.held && repeat.interval.count() > 0 && Clock::now() >= repeat.next) {
        events.push_back(ButtonEvent{repeat.button, true, repeat.port, true});
        repeat.next = Clock::now() + repeat.interval;
    }
    if (events.empty())
        return false;
    *event = events.front();
    events.pop_front();
    return true;
}

void SetRepeat(int delayMilliseconds, int intervalMilliseconds)
{
    repeat.delay = std::chrono::milliseconds(std::max(0, delayMilliseconds));
    repeat.interval = std::chrono::milliseconds(std::max(0, intervalMilliseconds));
    if (repeat.interval.count() == 0)
        repeat.held = false;
}

uint32_t GetHeldButtons()
{
    return ReadHeldButtons(ANY_PORT);
}

uint32_t GetHeldButtons(int port)
{
    return ReadHeldButtons(port);
}

bool IsHeld(Button button)
{
    return (ReadHeldButtons(ANY_PORT) & MakeButtonMask(button)) != 0;
}

bool IsHeld(Button button, int port)
{
    return (ReadHeldButtons(port) & MakeButtonMask(button)) != 0;
}

ButtonKind GetButtonKind(Button button)
{
    switch (button) {
    case Button::LEFT_TRIGGER:
    case Button::RIGHT_TRIGGER:
        return ButtonKind::TRIGGER;
    case Button::LEFT_STICK_UP:
    case Button::LEFT_STICK_DOWN:
    case Button::LEFT_STICK_LEFT:
    case Button::LEFT_STICK_RIGHT:
        return ButtonKind::STICK;
    default:
        break;
    }
    return ButtonKind::BUTTON;
}

int CountControllers()
{
    if (!started)
        return 0;
    ReadPads();
    int count = 0;
    for (xid::Device *device = xid::FirstDevice(); device != nullptr; device = xid::NextDevice(device)) {
        if (xid::GetClass(device) == xid::DeviceClass::GAME_CONTROLLER)
            count++;
    }
    return count;
}

const char *DescribeButton(Button button)
{
    switch (button) {
    case Button::A:
        return "A";
    case Button::B:
        return "B";
    case Button::X:
        return "X";
    case Button::Y:
        return "Y";
    case Button::BLACK:
        return "BLACK";
    case Button::WHITE:
        return "WHITE";
    case Button::START:
        return "START";
    case Button::BACK:
        return "BACK";
    case Button::DPAD_UP:
        return "D-PAD UP";
    case Button::DPAD_DOWN:
        return "D-PAD DOWN";
    case Button::DPAD_LEFT:
        return "D-PAD LEFT";
    case Button::DPAD_RIGHT:
        return "D-PAD RIGHT";
    case Button::LEFT_TRIGGER:
        return "LT";
    case Button::RIGHT_TRIGGER:
        return "RT";
    case Button::LEFT_THUMB:
        return "LS";
    case Button::RIGHT_THUMB:
        return "RS";
    case Button::LEFT_STICK_UP:
        return "STICK UP";
    case Button::LEFT_STICK_DOWN:
        return "STICK DOWN";
    case Button::LEFT_STICK_LEFT:
        return "STICK LEFT";
    case Button::LEFT_STICK_RIGHT:
        return "STICK RIGHT";
    }
    return "?";
}

}  // namespace xodk::input::gamepad
