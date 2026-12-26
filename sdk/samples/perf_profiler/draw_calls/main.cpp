// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// draw_calls: 144 crates, each drawn in immediate mode (glBegin/glEnd) with its texture bound and texturing and
// blending enabled before the draw and disabled after. Draw records (--draws) show 144 draws per frame at about
// 25 µs of CPU each, mostly state emission, with transform, texture stages and blend re-sent by every draw; CPU
// samples (--samples) put most of the remainder in glVertex3f.
// Fixes: "Static VBO" draws all crates from one vertex buffer object built at start-up; "Sort by texture" groups
// the draws by texture and sets state once per group. See README.md for the walkthrough.
// Controls: D-pad up/down selects a fix, A or left/right toggles it, BACK exits.

#include <GL/gl.h>
#include <GL/glext.h>
#include <SDL3/SDL.h>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <numbers>
#include <optional>
#include <vector>
#include <xodk.hpp>
#include "../common/meter.hpp"

namespace {

namespace gl = xodk::graphics::gl;
namespace ui = xodk::ui;
using xodk::input::gamepad::Button;

constexpr int WIDTH = 640;
constexpr int HEIGHT = 480;
constexpr float FULL_TURN = 2.0f * std::numbers::pi_v<float>;

// Fix switches; off at start so the problems are present.
bool oneBuffer = false;
bool byKind = false;

// --- Crates

// CRATES_ACROSS x CRATES_ACROSS crates, CRATE_SPACING apart, alternating between two textures.
constexpr int CRATES_ACROSS = 22;
constexpr int CRATE_COUNT = CRATES_ACROSS * CRATES_ACROSS;
constexpr float CRATE_SPACING = 1.6f;
constexpr float CRATE_HALF = 0.45f;
constexpr int KINDS = 2;
constexpr int CRATE_VERTICES = 24;  // 6 faces of 4 corners, as GL_QUADS
constexpr int TEXTURE_SIDE = 128;

struct CrateVertex {
    float x, y, z;
    float u, v;
    uint32_t colour;  // RGBA bytes: the face's shade
};

struct Crate {
    float x, z;
    float turn;  // around the vertical, in degrees
    int kind;
};

struct Crates {
    std::array<Crate, CRATE_COUNT> crates;
    std::array<CrateVertex, CRATE_VERTICES> model;  // one crate at the origin
    std::array<GLuint, KINDS> textures{};
    // Vertex buffer object with every crate pre-transformed, sorted by texture: texture 0 first, then texture 1.
    GLuint buffer = 0;
    std::array<int, CRATE_COUNT> slots{};  // each crate's place in the buffer, in crates
};

// Procedural crate texture: planks in a frame with a diagonal brace, light or dark wood.
GLuint MakeCrateTexture(int kind)
{
    std::vector<uint32_t> pixels(TEXTURE_SIDE * TEXTURE_SIDE);
    uint32_t base[3] = {kind == 0 ? 176u : 104u, kind == 0 ? 124u : 72u, kind == 0 ? 72u : 46u};
    for (int y = 0; y < TEXTURE_SIDE; y++) {
        for (int x = 0; x < TEXTURE_SIDE; x++) {
            uint32_t grain = (static_cast<uint32_t>(x * 7 + (y / 16) * 131) * 2654435761u) >> 28;
            bool frame = x < 10 || y < 10 || x >= TEXTURE_SIDE - 10 || y >= TEXTURE_SIDE - 10 || std::abs(x - y) < 8;
            bool gap = y % 16 < 1;
            uint32_t shade = frame ? 70 : gap ? 45 : 92 + grain;
            uint32_t red = base[0] * shade / 100;
            uint32_t green = base[1] * shade / 100;
            uint32_t blue = base[2] * shade / 100;
            pixels[static_cast<size_t>(y * TEXTURE_SIDE + x)] = red | (green << 8) | (blue << 16) | 0xFF000000u;
        }
    }
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, TEXTURE_SIDE, TEXTURE_SIDE, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    glBindTexture(GL_TEXTURE_2D, 0);
    return texture;
}

// One crate's 24 vertices: four per face, with texture coordinates and a per-face shade (light from above).
void MakeModel(Crates &crates)
{
    // Per face: the four corners as signs of x, y and z, and the face's shade.
    struct Face {
        int corners[4][3];
        uint32_t shade;
    };
    const Face faces[6] = {
        {{{-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}}, 200},      {{{1, -1, -1}, {-1, -1, -1}, {-1, 1, -1}, {1, 1, -1}}, 150},
        {{{1, -1, 1}, {1, -1, -1}, {1, 1, -1}, {1, 1, 1}}, 180},      {{{-1, -1, -1}, {-1, -1, 1}, {-1, 1, 1}, {-1, 1, -1}}, 165},
        {{{-1, 1, 1}, {1, 1, 1}, {1, 1, -1}, {-1, 1, -1}}, 255},      {{{-1, -1, -1}, {1, -1, -1}, {1, -1, 1}, {-1, -1, 1}}, 90},
    };
    const float corners[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    size_t vertex = 0;
    for (const Face &face : faces) {
        for (int corner = 0; corner < 4; corner++) {
            uint32_t shade = face.shade;
            const int *sign = face.corners[corner];
            crates.model[vertex++] = CrateVertex{static_cast<float>(sign[0]) * CRATE_HALF, static_cast<float>(sign[1]) * CRATE_HALF,
                                                 static_cast<float>(sign[2]) * CRATE_HALF, corners[corner][0], corners[corner][1],
                                                 shade | (shade << 8) | (shade << 16) | 0xFF000000u};
        }
    }
}

void MakeCrates(Crates &crates)
{
    MakeModel(crates);
    for (int kind = 0; kind < KINDS; kind++)
        crates.textures[static_cast<size_t>(kind)] = MakeCrateTexture(kind);
    for (int row = 0; row < CRATES_ACROSS; row++) {
        for (int column = 0; column < CRATES_ACROSS; column++) {
            float x = (static_cast<float>(column) - (CRATES_ACROSS - 1) / 2.0f) * CRATE_SPACING;
            float z = (static_cast<float>(row) - (CRATES_ACROSS - 1) / 2.0f) * CRATE_SPACING;
            auto turn = static_cast<float>((row * 37 + column * 53) % 90);
            crates.crates[static_cast<size_t>(row * CRATES_ACROSS + column)] = Crate{x, z, turn, (row + column) % KINDS};
        }
    }
    // Builds the buffer: crates transformed once on the CPU, grouped by texture.
    std::vector<CrateVertex> vertices;
    vertices.reserve(CRATE_COUNT * CRATE_VERTICES);
    for (int kind = 0; kind < KINDS; kind++) {
        for (int index = 0; index < CRATE_COUNT; index++) {
            const Crate &crate = crates.crates[static_cast<size_t>(index)];
            if (crate.kind != kind)
                continue;
            crates.slots[static_cast<size_t>(index)] = static_cast<int>(vertices.size()) / CRATE_VERTICES;
            float angle = crate.turn * FULL_TURN / 360.0f;
            float cosine = std::cos(angle);
            float sine = std::sin(angle);
            for (CrateVertex corner : crates.model) {
                float x = corner.x * cosine + corner.z * sine;
                float z = corner.z * cosine - corner.x * sine;
                corner.x = x + crate.x;
                corner.y += CRATE_HALF;
                corner.z = z + crate.z;
                vertices.push_back(corner);
            }
        }
    }
    glGenBuffers(1, &crates.buffer);
    glBindBuffer(GL_ARRAY_BUFFER, crates.buffer);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertices.size() * sizeof(CrateVertex)), vertices.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

// Per-object state setup, as naive per-object rendering code does it: bind the texture, enable texturing, set an
// opaque blend. Without "Sort by texture" this runs, and FinishCrateState undoes it, for every crate.
void StartCrateState(const Crates &crates, int kind)
{
    glBindTexture(GL_TEXTURE_2D, crates.textures[static_cast<size_t>(kind)]);
    glEnable(GL_TEXTURE_2D);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ZERO);
}

void FinishCrateState()
{
    glDisable(GL_BLEND);
    glDisable(GL_TEXTURE_2D);
}

// One crate in immediate mode: 24 vertices submitted one call at a time, positioned by the model-view matrix.
void DrawCrateImmediately(const Crates &crates, const Crate &crate)
{
    glPushMatrix();
    glTranslatef(crate.x, CRATE_HALF, crate.z);
    glRotatef(crate.turn, 0.0f, 1.0f, 0.0f);
    glBegin(GL_QUADS);
    for (const CrateVertex &corner : crates.model) {
        glColor4ubv(reinterpret_cast<const GLubyte *>(&corner.colour));
        glTexCoord2f(corner.u, corner.v);
        glVertex3f(corner.x, corner.y, corner.z);
    }
    glEnd();
    glPopMatrix();
}

void PointAtBuffer(const Crates &crates)
{
    glBindBuffer(GL_ARRAY_BUFFER, crates.buffer);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(3, GL_FLOAT, sizeof(CrateVertex), reinterpret_cast<const void *>(offsetof(CrateVertex, x)));
    glTexCoordPointer(2, GL_FLOAT, sizeof(CrateVertex), reinterpret_cast<const void *>(offsetof(CrateVertex, u)));
    glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(CrateVertex), reinterpret_cast<const void *>(offsetof(CrateVertex, colour)));
}

void LeaveBuffer()
{
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

// Draws the crates according to the fix switches. "Sort by texture": grouped by texture, state set once per group;
// otherwise in grid order (textures alternating), with per-crate state setup and teardown. "Static VBO": from the
// vertex buffer object (one draw per texture, or one per crate); otherwise immediate mode.
void DrawCrates(const Crates &crates)
{
    if (oneBuffer)
        PointAtBuffer(crates);
    if (byKind) {
        for (int kind = 0; kind < KINDS; kind++) {
            StartCrateState(crates, kind);
            glDisable(GL_BLEND);
            if (oneBuffer) {
                glDrawArrays(GL_QUADS, kind * (CRATE_COUNT / KINDS) * CRATE_VERTICES, (CRATE_COUNT / KINDS) * CRATE_VERTICES);
            } else {
                for (const Crate &crate : crates.crates) {
                    if (crate.kind == kind)
                        DrawCrateImmediately(crates, crate);
                }
            }
        }
        glDisable(GL_TEXTURE_2D);
    } else {
        for (int index = 0; index < CRATE_COUNT; index++) {
            const Crate &crate = crates.crates[static_cast<size_t>(index)];
            StartCrateState(crates, crate.kind);
            if (oneBuffer)
                glDrawArrays(GL_QUADS, crates.slots[static_cast<size_t>(index)] * CRATE_VERTICES, CRATE_VERTICES);
            else
                DrawCrateImmediately(crates, crate);
            FinishCrateState();
        }
    }
    if (oneBuffer)
        LeaveBuffer();
}

void DrawFloor()
{
    constexpr float EDGE = CRATES_ACROSS * CRATE_SPACING * 0.6f;
    glColor3ub(70, 76, 84);
    glBegin(GL_QUADS);
    glVertex3f(-EDGE, 0.0f, EDGE);
    glVertex3f(EDGE, 0.0f, EDGE);
    glVertex3f(EDGE, 0.0f, -EDGE);
    glVertex3f(-EDGE, 0.0f, -EDGE);
    glEnd();
}

void SetUpCamera(float time)
{
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    float aspect = static_cast<float>(WIDTH) / HEIGHT;
    glFrustum(-0.5 * aspect, 0.5 * aspect, -0.5, 0.5, 1.0, 60.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glTranslatef(0.0f, -1.0f, -18.0f);
    glRotatef(32.0f, 1.0f, 0.0f, 0.0f);
    glRotatef(time * 6.0f, 0.0f, 1.0f, 0.0f);
}

// --- Overlay and fix panel

// Frame statistics overlay (top left), from the most recent frame statistics report.
void DrawNumbers(gl::TextFont *font, const gl::FrameReport &report)
{
    (void)font;
    perf_meter::DrawFrameMeter(report, xodk::profile::GetFrameBudget(), "DRAW CALLS");
}

// Maps an SDL gamepad button to the ui::PressForm button.
std::optional<Button> FormButton(int button)
{
    switch (button) {
    case SDL_GAMEPAD_BUTTON_DPAD_UP:
        return Button::DPAD_UP;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
        return Button::DPAD_DOWN;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
        return Button::DPAD_LEFT;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
        return Button::DPAD_RIGHT;
    case SDL_GAMEPAD_BUTTON_SOUTH:
        return Button::A;
    default:
        return std::nullopt;
    }
}

// The fix panel (bottom right) with its button hints.
void DrawFixes(std::span<const ui::Field> fields, ui::FormState &form)
{
    constexpr float PANEL_WIDTH = 540.0f;
    constexpr float ROW_HEIGHT = 32.0f;
    ui::Rect screen = ui::GetScreenArea();
    float height = 96.0f + ROW_HEIGHT * static_cast<float>(fields.size());
    ui::Panel panel = ui::DrawPanel(ui::Rect{screen.w - PANEL_WIDTH - 16.0f, screen.h - height - 16.0f, PANEL_WIDTH, height}, 12.0f);
    ui::DrawPanelHeading(panel, "Fixes");
    ui::DrawForm(ui::Rect{panel.x, panel.y, panel.width, ROW_HEIGHT * static_cast<float>(fields.size())}, fields, form, ROW_HEIGHT);
    ui::DrawHints(panel.x, panel.bottom - 20.0f, {{ui::ArrowGlyph(ui::ButtonShape::UP_DOWN), "choose"}, {ui::GamepadGlyph(Button::A), "change"}});
}

bool IsQuit(const SDL_Event &event)
{
    if (event.type == SDL_EVENT_QUIT)
        return true;
    return event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && event.gbutton.button == SDL_GAMEPAD_BUTTON_BACK;
}

}  // namespace

int main()
{
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        std::printf("draw_calls: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_Window *window = SDL_CreateWindow("Draw calls", WIDTH, HEIGHT, SDL_WINDOW_OPENGL);
    SDL_GLContext context = window != nullptr ? SDL_GL_CreateContext(window) : nullptr;
    if (context == nullptr || !ui::OpenOverlay()) {
        std::printf("draw_calls: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_SetSwapInterval(1);
    static Crates crates;
    MakeCrates(crates);
    glEnable(GL_DEPTH_TEST);
    glClearColor(0.16f, 0.18f, 0.22f, 1.0f);
    gl::TextFont *font = gl::CreateTextFont();
    gl::FrameStatistics *statistics = gl::CreateFrameStatistics({.reportSeconds = 1.0f, .name = "draw_calls"});
    const std::array<ui::Field, 2> fields = {ui::Field{.kind = ui::FieldKind::SWITCH, .label = "Static VBO", .on = &oneBuffer},
                                             ui::Field{.kind = ui::FieldKind::SWITCH, .label = "Sort by texture", .on = &byKind}};
    ui::FormState form;
    std::printf("draw_calls: ready\n");

    bool running = true;
    Uint64 start = SDL_GetTicks();
    while (running) {
        gl::BeginFrame(statistics);
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_GAMEPAD_ADDED)
                SDL_OpenGamepad(event.gdevice.which);
            if (IsQuit(event))
                running = false;
            if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
                if (std::optional<Button> button = FormButton(event.gbutton.button)) {
                    if (ui::PressForm(fields, form, *button).result == ui::FormResult::CHANGED)
                        std::printf("draw_calls: static VBO %s, sort by texture %s\n", oneBuffer ? "on" : "off", byKind ? "on" : "off");
                }
            }
        }
        float time = static_cast<float>(SDL_GetTicks() - start) / 1000.0f;
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        SetUpCamera(time);
        DrawFloor();
        {
            XODK_PROFILE_SCOPE("crates");
            gl::BeginPass(statistics, "crates");
            DrawCrates(crates);
            gl::EndPass(statistics);
        }
        ui::BeginFrame();
        DrawNumbers(font, gl::GetLastFrameReport(statistics));
        DrawFixes(fields, form);
        ui::EndFrame();
        static_cast<void>(gl::EndFrame(statistics));
        SDL_GL_SwapWindow(window);
    }
    gl::DestroyFrameStatistics(statistics);
    gl::DestroyTextFont(font);
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
