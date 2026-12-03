// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// SDL input's tests: how long SDL's joystick start-up takes, the devices found (names, joystick and gamepad types,
// player index = port, the extra pressure axes), rumble through SDL's haptic API, SDL's virtual joysticks, and the
// message box's own input staying out of SDL's gamepads. Each check prints "sdl_input: PASS ...", "FAIL ..." or
// "SKIP ..." to the debug output, and the status screen (tests/common/test_status.hpp) shows the progress; the pad
// checks are skipped when no pad is plugged in.
//
// The message box checks need presses on the pad in port 1, which the screen asks for; in xemu, the OXOS virtual pad
// makes them (tools/xemu_screenshot.py, after the other groups have run):
//     --steps wait:60,START,wait:2,A,wait:3,B,wait:3,X@4,wait:1,A,wait:3,A+Y@1,wait:4,A,wait:5,shot

#include <SDL3/SDL.h>
#include <cstdio>
#include <xodk.hpp>

#include "test_status.hpp"

namespace status = tests::status;

namespace {

int failures = 0;

void Report(const char *result, const char *check, const char *detail)
{
    if (SDL_strcmp(result, "FAIL") == 0)
        failures++;
    status::Verdict verdict = status::Verdict::PASS;
    if (SDL_strcmp(result, "FAIL") == 0)
        verdict = status::Verdict::FAIL;
    else if (SDL_strcmp(result, "SKIP") == 0)
        verdict = status::Verdict::SKIP;
    status::Report(verdict, "sdl_input: %s %s %s\n", result, check, detail);
}

void Report(bool passed, const char *check, const char *detail)
{
    Report(passed ? "PASS" : "FAIL", check, detail);
}

const char *NameOfJoystickType(SDL_JoystickType type)
{
    switch (type) {
    case SDL_JOYSTICK_TYPE_GAMEPAD:
        return "gamepad";
    case SDL_JOYSTICK_TYPE_WHEEL:
        return "wheel";
    case SDL_JOYSTICK_TYPE_ARCADE_STICK:
        return "arcade stick";
    default:
        return "other";
    }
}

// --- The devices

void TestDevice(SDL_JoystickID id)
{
    char detail[200];
    SDL_Joystick *joystick = SDL_OpenJoystick(id);
    if (joystick == nullptr) {
        Report(false, "open", SDL_GetError());
        return;
    }
    const char *name = SDL_GetJoystickName(joystick);
    SDL_JoystickType type = SDL_GetJoystickType(joystick);
    bool gamepad = SDL_IsGamepad(id);
    SDL_GamepadType gamepadType = SDL_GetGamepadTypeForID(id);
    std::snprintf(detail, sizeof(detail), "\"%s\" %04x:%04x, %s, gamepad %s (%s), player %d, %d axes %d buttons %d hats", name != nullptr ? name : "",
                  SDL_GetJoystickVendor(joystick), SDL_GetJoystickProduct(joystick), NameOfJoystickType(type), gamepad ? "yes" : "no",
                  SDL_GetGamepadStringForType(gamepadType), SDL_GetJoystickPlayerIndex(joystick), SDL_GetNumJoystickAxes(joystick),
                  SDL_GetNumJoystickButtons(joystick), SDL_GetNumJoystickHats(joystick));
    bool named = name != nullptr && SDL_strncmp(name, "Xbox", 4) == 0;
    bool shaped = !gamepad || (SDL_GetNumJoystickAxes(joystick) == 12 && gamepadType == SDL_GAMEPAD_TYPE_XBOX360);
    Report(named && shaped && SDL_GetJoystickPlayerIndex(joystick) >= 0, "device", detail);

    if (!gamepad) {
        SDL_CloseJoystick(joystick);
        return;
    }
    // SDL 3 leaves gamepads out of SDL_IsJoystickHaptic and SDL_OpenHapticFromJoystick (they rumble with
    // SDL_RumbleGamepad) unless SDL2_COMPAT is set, as sdl2-compat does; SDL_OpenHaptic takes them by haptic ID.
    SDL_SetHint("SDL2_COMPAT", "1");
    bool isHaptic = SDL_IsJoystickHaptic(joystick);
    SDL_Haptic *haptic = isHaptic ? SDL_OpenHapticFromJoystick(joystick) : nullptr;
    SDL_ResetHint("SDL2_COMPAT");
    int hapticCount = 0;
    SDL_HapticID *haptics = SDL_GetHaptics(&hapticCount);
    SDL_Haptic *byId = hapticCount > 0 ? SDL_OpenHaptic(haptics[0]) : nullptr;
    bool sameDevice = byId != nullptr && byId == haptic;
    if (byId != nullptr)
        SDL_CloseHaptic(byId);
    SDL_free(haptics);
    bool leftRight = haptic != nullptr && (SDL_GetHapticFeatures(haptic) & SDL_HAPTIC_LEFTRIGHT) != 0;
    bool rumble = haptic != nullptr && SDL_InitHapticRumble(haptic) && SDL_PlayHapticRumble(haptic, 0.5f, 200);
    SDL_HapticEffect effect;
    SDL_zero(effect);
    effect.type = SDL_HAPTIC_LEFTRIGHT;
    effect.leftright.length = 150;
    effect.leftright.large_magnitude = 0x8000;
    effect.leftright.small_magnitude = 0x4000;
    int effectId = haptic != nullptr ? SDL_CreateHapticEffect(haptic, &effect) : -1;
    bool ran = effectId >= 0 && SDL_RunHapticEffect(haptic, effectId, 1);
    bool runningAfterStart = ran && SDL_GetHapticEffectStatus(haptic, effectId);
    SDL_Delay(300);
    SDL_UpdateJoysticks();
    bool stoppedAfterLength = ran && !SDL_GetHapticEffectStatus(haptic, effectId);
    std::snprintf(detail, sizeof(detail), "haptic %s (same by ID %s), left-right %s, rumble %s, effect %s (playing %s, then stopped %s)",
                  isHaptic ? "yes" : "no", sameDevice ? "yes" : "no", leftRight ? "yes" : "no", rumble ? "played" : SDL_GetError(), ran ? "ran" : "failed",
                  runningAfterStart ? "yes" : "no", stoppedAfterLength ? "yes" : "no");
    Report(isHaptic && sameDevice && leftRight && rumble && ran && runningAfterStart && stoppedAfterLength, "haptic", detail);
    if (haptic != nullptr)
        SDL_CloseHaptic(haptic);
    SDL_CloseJoystick(joystick);
}

void TestDevices()
{
    int count = 0;
    SDL_JoystickID *joysticks = SDL_GetJoysticks(&count);
    int hapticCount = 0;
    SDL_HapticID *haptics = SDL_GetHaptics(&hapticCount);
    SDL_free(haptics);
    int gamepads = 0;
    for (int index = 0; index < count; index++) {
        if (SDL_IsGamepad(joysticks[index]))
            gamepads++;
    }
    char detail[96];
    std::snprintf(detail, sizeof(detail), "%d joystick(s), %d gamepad(s), %d haptic device(s)", count, gamepads, hapticCount);
    Report(hapticCount == gamepads, "enumeration", detail);
    if (count == 0)
        Report("SKIP", "device", "no pad plugged in");
    for (int index = 0; index < count; index++)
        TestDevice(joysticks[index]);
    SDL_free(joysticks);
}

// --- Hotplug

// Counts the gamepad added events for joystick that arrive within milliseconds (counted already: given).
int CountGamepadAdded(SDL_JoystickID joystick, int counted, Uint64 milliseconds)
{
    Uint64 end = SDL_GetTicks() + milliseconds;
    while (SDL_GetTicks() < end) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_GAMEPAD_ADDED && event.gdevice.which == joystick)
                counted++;
        }
        SDL_Delay(10);
    }
    return counted;
}

// Pads that finish enumerating after SDL_Init come as joystick added events; waits up to 5 s for the first. A pad
// that comes then must be announced as a gamepad once (the first of its kind came twice in v0.1.4).
void TestHotplug(Uint64 start)
{
    int count = 0;
    SDL_free(SDL_GetJoysticks(&count));
    char detail[96];
    if (count > 0) {
        std::snprintf(detail, sizeof(detail), "%d joystick(s) at start-up", count);
        Report(true, "hotplug", detail);
        return;
    }
    int gamepadAdded = 0;
    while (SDL_GetTicks() - start < 5000) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_GAMEPAD_ADDED) {
                gamepadAdded++;
                continue;
            }
            if (event.type != SDL_EVENT_JOYSTICK_ADDED)
                continue;
            SDL_JoystickID joystick = event.jdevice.which;
            std::snprintf(detail, sizeof(detail), "joystick %u added %llu ms after SDL_Init began", static_cast<unsigned>(joystick),
                          static_cast<unsigned long long>(SDL_GetTicks() - start));
            Report(true, "hotplug", detail);
            int added = CountGamepadAdded(joystick, gamepadAdded, 500);
            std::snprintf(detail, sizeof(detail), "%d gamepad added event(s) for joystick %u", added, static_cast<unsigned>(joystick));
            Report(added == 1, "hotplug gamepad added once", detail);
            return;
        }
        SDL_Delay(10);
    }
    Report("SKIP", "hotplug", "no joystick came within 5 s");
}

// --- Virtual joysticks

void TestVirtualJoystick()
{
    SDL_VirtualJoystickDesc description;
    SDL_INIT_INTERFACE(&description);
    description.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    description.naxes = SDL_GAMEPAD_AXIS_COUNT;
    description.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    description.name = "Virtual Test Pad";
    SDL_JoystickID id = SDL_AttachVirtualJoystick(&description);
    SDL_Joystick *joystick = id != 0 ? SDL_OpenJoystick(id) : nullptr;
    bool moved = false;
    if (joystick != nullptr) {
        (void)SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX, 12345);
        (void)SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, true);
        SDL_UpdateJoysticks();
        moved = SDL_GetJoystickAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX) == 12345 && SDL_GetJoystickButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH);
        SDL_CloseJoystick(joystick);
    }
    bool detached = id != 0 && SDL_DetachVirtualJoystick(id);
    char detail[96];
    std::snprintf(detail, sizeof(detail), "attached %s, input %s, detached %s", id != 0 ? "yes" : SDL_GetError(), moved ? "read back" : "lost",
                  detached ? "yes" : "no");
    Report(id != 0 && moved && detached, "virtual joystick", detail);
}

// --- The message box's input
//
// SDL_ShowMessageBox reads the pads itself. The press that answers it, the controls still held when it closes and the
// presses and releases made while it was up must not reach the title as gamepad events, and SDL's gamepad must match
// the pad afterwards (src/engines/sdl3/joystick/sdl_joystick.h, HoldGameControllerReports).

// A bit for each SDL_GamepadButton.
uint32_t ButtonBit(SDL_GamepadButton button)
{
    return 1u << static_cast<uint32_t>(button);
}

// The gamepad buttons pressed and let go in the events of the next milliseconds.
struct ButtonEvents {
    uint32_t pressed;
    uint32_t released;
};

ButtonEvents CollectButtonEvents(Uint64 milliseconds)
{
    ButtonEvents events{0, 0};
    Uint64 start = SDL_GetTicks();
    while (SDL_GetTicks() - start < milliseconds) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN)
                events.pressed |= ButtonBit(static_cast<SDL_GamepadButton>(event.gbutton.button));
            else if (event.type == SDL_EVENT_GAMEPAD_BUTTON_UP)
                events.released |= ButtonBit(static_cast<SDL_GamepadButton>(event.gbutton.button));
        }
        SDL_Delay(10);
    }
    return events;
}

// Waits up to milliseconds for button to be pressed; false when it was not.
bool WaitForPress(SDL_GamepadButton button, Uint64 milliseconds)
{
    Uint64 start = SDL_GetTicks();
    while (SDL_GetTicks() - start < milliseconds) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && event.gbutton.button == button)
                return true;
        }
        SDL_Delay(10);
    }
    return false;
}

// Shows a box with OK (1, A) and Cancel (0, B), answered within 20 s; the answer, or -1 when nobody answered.
int AskWithBox(const char *message)
{
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel"},
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "OK"},
    };
    SDL_MessageBoxData box{SDL_MESSAGEBOX_INFORMATION, nullptr, "sdl_input", message, 2, buttons, nullptr};
    // The escape button's ID is 0, so an unanswered box is told apart by the time it took.
    SDL_SetHint("XODK_MESSAGEBOX_TIMEOUT", "20000");
    status::Pause();
    Uint64 opened = SDL_GetTicks();
    int answer = -1;
    bool shown = SDL_ShowMessageBox(&box, &answer);
    bool timedOut = SDL_GetTicks() - opened >= 20000;
    status::Resume();
    SDL_ResetHint("XODK_MESSAGEBOX_TIMEOUT");
    return shown && !timedOut ? answer : -1;
}

// Checks that none of buttons was pressed in events and that the gamepad has none of them held.
void CheckNothingReached(const char *check, SDL_Gamepad *gamepad, const ButtonEvents &events, uint32_t buttons)
{
    uint32_t held = 0;
    for (int button = 0; button < SDL_GAMEPAD_BUTTON_COUNT; button++) {
        if (SDL_GetGamepadButton(gamepad, static_cast<SDL_GamepadButton>(button)))
            held |= ButtonBit(static_cast<SDL_GamepadButton>(button));
    }
    char detail[96];
    std::snprintf(detail, sizeof(detail), "pressed 0x%X, released 0x%X, held 0x%X", events.pressed, events.released, held);
    Report((events.pressed & buttons) == 0 && (held & buttons) == 0, check, detail);
}

void TestMessageBoxInput()
{
    int count = 0;
    SDL_JoystickID *gamepads = SDL_GetGamepads(&count);
    SDL_Gamepad *gamepad = count > 0 ? SDL_OpenGamepad(gamepads[0]) : nullptr;
    SDL_free(gamepads);
    if (gamepad == nullptr) {
        Report("SKIP", "message box input", "no gamepad");
        return;
    }
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    status::SetDetail("press START on the pad to begin");
    if (!WaitForPress(SDL_GAMEPAD_BUTTON_START, 120000)) {
        Report("SKIP", "message box input", "START was not pressed within 2 minutes");
        SDL_CloseGamepad(gamepad);
        return;
    }
    const uint32_t A = ButtonBit(SDL_GAMEPAD_BUTTON_SOUTH);
    const uint32_t B = ButtonBit(SDL_GAMEPAD_BUTTON_EAST);
    const uint32_t X = ButtonBit(SDL_GAMEPAD_BUTTON_WEST);
    const uint32_t Y = ButtonBit(SDL_GAMEPAD_BUTTON_NORTH);

    // The A that answers the box, and the B that cancels the next.
    int answer = AskWithBox("Press A.");
    Report(answer == 1, "box answered with A", answer == 1 ? "OK" : "no answer, or Cancel");
    CheckNothingReached("the A that answered the box does not reach SDL", gamepad, CollectButtonEvents(1500), A);
    answer = AskWithBox("Press B.");
    Report(answer == 0, "box cancelled with B", answer == 0 ? "Cancel" : "no answer, or OK");
    CheckNothingReached("the B that cancelled the box does not reach SDL", gamepad, CollectButtonEvents(1500), B);

    // X held when the box opens and let go while it is up: SDL lets go of it too.
    status::SetDetail("hold X, let go of it in the box, then press A");
    bool xHeld = WaitForPress(SDL_GAMEPAD_BUTTON_WEST, 20000);
    Report(xHeld, "X held before the box", xHeld ? "pressed" : "X was not pressed within 20 s");
    answer = AskWithBox("Let go of X, then press A.");
    ButtonEvents events = CollectButtonEvents(1500);
    char detail[96];
    std::snprintf(detail, sizeof(detail), "answer %d, released 0x%X, X held %s", answer, events.released,
                  SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_WEST) ? "yes" : "no");
    Report(answer == 1 && (events.released & X) != 0 && !SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_WEST),
           "X let go while the box was up is let go in SDL", detail);
    CheckNothingReached("no press of the box's time reaches SDL", gamepad, events, A | X);

    // A and Y pressed together: A answers, Y is still held when the box closes.
    status::SetDetail("press A and Y together");
    answer = AskWithBox("Press A and Y together.");
    Report(answer == 1, "box answered with A and Y", answer == 1 ? "OK" : "no answer, or Cancel");
    CheckNothingReached("a button held when the box closed does not reach SDL", gamepad, CollectButtonEvents(2500), A | Y);

    // The pad works as before afterwards.
    status::SetDetail("press A");
    bool pressedLater = WaitForPress(SDL_GAMEPAD_BUTTON_SOUTH, 15000);
    Report(pressedLater, "a later A reaches SDL", pressedLater ? "pressed" : "no A within 15 s");
    SDL_CloseGamepad(gamepad);
}

}  // namespace

int main(int, char **)
{
    (void)xodk::graphics::video::SetMode(640, 480, 32, xodk::graphics::video::DEFAULT_REFRESH_HZ);
    status::Start("sdl_input", 5);
    status::Begin("start-up");
    Uint64 start = SDL_GetTicks();
    if (!SDL_Init(SDL_INIT_GAMEPAD | SDL_INIT_HAPTIC)) {
        status::Report(status::Verdict::FAIL, "sdl_input: FAIL SDL_Init %s\n", SDL_GetError());
        status::Finish();
        return 1;
    }
    char detail[64];
    std::snprintf(detail, sizeof(detail), "%llu ms", static_cast<unsigned long long>(SDL_GetTicks() - start));
    Report(SDL_GetTicks() - start <= 1600, "start-up", detail);
    status::Begin("hotplug");
    TestHotplug(start);
    status::Begin("devices");
    TestDevices();
    status::Begin("virtual joystick");
    TestVirtualJoystick();
    status::Begin("message box input");
    TestMessageBoxInput();
    std::printf("sdl_input: %s (%d failures)\n", failures == 0 ? "ALL PASS" : "DONE", failures);
    status::Finish();
    SDL_Quit();
    for (;;)
        SDL_Delay(1000);
}
