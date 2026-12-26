// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// nv2a_pipeline: a wasteful eight-stage register combiner set-up with seven dead stages, a long vertex program over a
// grid, and anisotropic filtering on a grazing floor. The profiler's NV2A pipeline findings and what-if switches
// isolate each cost: W3 one-combiner-stage, W1 one-pixel-scissor (vertex work left after fill is removed) and W4
// anisotropy-off. Fix switches: Short program, Minimal combiner and Anisotropy off.
// See README.md for the walkthrough.
// Controls: D-pad up/down selects a fix, A or left/right toggles it, BACK exits.

#include <GL/gl.h>
#include <GL/glext.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>
#include <xodk.hpp>
#include "../common/meter.hpp"

namespace {

namespace gl = xodk::graphics::gl;
namespace ui = xodk::ui;
using xodk::input::gamepad::Button;

constexpr int WIDTH = 640;
constexpr int HEIGHT = 480;

// The long program's chain of MAD instructions: 96 more instructions than the short program, same vertex transform.
constexpr int LONG_CHAIN_INSTRUCTIONS = 96;
// The floor texture's side and the tiles it repeats over each quad's coordinates.
constexpr int FLOOR_TEXTURE_SIDE = 128;
constexpr int FLOOR_TEXTURE_CELLS = 8;
constexpr int TERRAIN_COLUMNS = 220;
constexpr int TERRAIN_ROWS = 165;

// Fix switches; off at start so the problems are present.
bool shortProgram = false;
bool minimalCombiner = false;
bool anisotropyOff = false;

struct Vertex {
    float position[3];
    uint8_t color[4];
    float texcoord[2];
};

struct Terrain {
    GLuint vertexBuffer = 0;
    GLuint indexBuffer = 0;
    GLsizei indexCount = 0;
};

// --- The floor texture

// A checker of warm tiles with narrow dark grout lines: high-frequency detail that a grazing view minifies along one
// axis, so anisotropic filtering changes what it costs and how sharp it stays towards the horizon.
GLuint MakeFloorTexture()
{
    std::vector<uint8_t> pixels(static_cast<size_t>(FLOOR_TEXTURE_SIDE * FLOOR_TEXTURE_SIDE * 4));
    const int cell = FLOOR_TEXTURE_SIDE / FLOOR_TEXTURE_CELLS;
    for (int y = 0; y < FLOOR_TEXTURE_SIDE; y++) {
        for (int x = 0; x < FLOOR_TEXTURE_SIDE; x++) {
            const int column = x / cell;
            const int row = y / cell;
            const int localX = x % cell;
            const int localY = y % cell;
            const bool grout = localX < 2 || localY < 2;
            const bool light = ((column + row) & 1) != 0;
            const float fine = static_cast<float>((x * 7 + y * 13) % 11) / 10.0f;
            auto colour = [&](float base, float groutColour) {
                const float value = grout ? groutColour : base * (0.82f + 0.18f * fine);
                return static_cast<uint8_t>(value * 255.0f);
            };
            const size_t offset = static_cast<size_t>((y * FLOOR_TEXTURE_SIDE + x) * 4);
            if (light) {
                pixels[offset] = colour(0.86f, 0.18f);
                pixels[offset + 1] = colour(0.62f, 0.18f);
                pixels[offset + 2] = colour(0.36f, 0.18f);
            } else {
                pixels[offset] = colour(0.22f, 0.12f);
                pixels[offset + 1] = colour(0.42f, 0.12f);
                pixels[offset + 2] = colour(0.58f, 0.12f);
            }
            pixels[offset + 3] = 255;
        }
    }
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, GL_TRUE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, FLOOR_TEXTURE_SIDE, FLOOR_TEXTURE_SIDE, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    glBindTexture(GL_TEXTURE_2D, 0);
    return texture;
}

// --- The vertex programs

// The terrain's ARB vertex program: the model-view-projection transform, the colour and the texture coordinates, and
// when chainInstructions is nonzero a chain of that many MAD instructions folded into the vertex colour. The short
// program (0) has the same transform and nearly the same colour; the long one pays 96 more slots for each vertex.
std::string BuildVertexProgram(int chainInstructions)
{
    std::string text = "!!ARBvp1.0\n"
                       "PARAM mvp[4] = { state.matrix.mvp };\n"
                       "PARAM fold = program.env[0];\n"
                       "PARAM tint = program.env[1];\n"
                       "TEMP waste;\n"
                       "DP4 result.position.x, mvp[0], vertex.position;\n"
                       "DP4 result.position.y, mvp[1], vertex.position;\n"
                       "DP4 result.position.z, mvp[2], vertex.position;\n"
                       "DP4 result.position.w, mvp[3], vertex.position;\n"
                       "MOV result.texcoord[0], vertex.texcoord[0];\n";
    if (chainInstructions == 0) {
        text += "MOV result.color, vertex.color;\n";
    } else {
        text += "MOV waste, vertex.position;\n";
        for (int instruction = 0; instruction < chainInstructions; instruction++)
            text += "MAD waste, waste, fold, vertex.position;\n";
        text += "MAD result.color, waste, tint, vertex.color;\n";
    }
    text += "END\n";
    return text;
}

GLuint LoadProgram(const std::string &text)
{
    GLuint program = 0;
    glGenProgramsARB(1, &program);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, program);
    glProgramStringARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_FORMAT_ASCII_ARB, static_cast<GLsizei>(text.size()), text.c_str());
    GLint errorPosition = -1;
    glGetIntegerv(GL_PROGRAM_ERROR_POSITION_ARB, &errorPosition);
    if (errorPosition != -1) {
        std::printf("nv2a_pipeline: vertex program error at %d: %s\n", errorPosition,
                    reinterpret_cast<const char *>(glGetString(GL_PROGRAM_ERROR_STRING_ARB)));
    }
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, 0);
    return program;
}

// --- The terrain mesh

Terrain MakeTerrain()
{
    Terrain terrain;
    std::vector<Vertex> vertices(static_cast<size_t>((TERRAIN_COLUMNS + 1) * (TERRAIN_ROWS + 1)));
    auto height = [](float x, float z) {
        return 0.95f + 0.34f * std::sin(x * 1.15f + z * 0.65f) + 0.16f * std::cos(z * 1.60f - x * 0.45f);
    };
    auto vertexIndex = [](int column, int row) {
        return row * (TERRAIN_COLUMNS + 1) + column;
    };
    auto byte = [](float value) {
        return static_cast<uint8_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f);
    };
    for (int row = 0; row <= TERRAIN_ROWS; row++) {
        for (int column = 0; column <= TERRAIN_COLUMNS; column++) {
            const float u = static_cast<float>(column) / TERRAIN_COLUMNS;
            const float v = static_cast<float>(row) / TERRAIN_ROWS;
            const float x = -2.6f + u * 5.2f;
            const float z = -4.7f + v * 4.2f;
            const float y = height(x, z);
            const float shade = (y - 0.55f) / 0.9f;
            vertices[static_cast<size_t>(vertexIndex(column, row))] = Vertex{
                {x, y, z},
                {byte(0.35f + 0.45f * shade), byte(0.62f + 0.25f * shade), byte(0.40f + 0.50f * shade), 255},
                {u * 4.0f, v * 3.2f}};
        }
    }
    std::vector<uint16_t> indices;
    indices.reserve(static_cast<size_t>(TERRAIN_COLUMNS * TERRAIN_ROWS * 6));
    for (int row = 0; row < TERRAIN_ROWS; row++) {
        for (int column = 0; column < TERRAIN_COLUMNS; column++) {
            const uint16_t topLeft = static_cast<uint16_t>(vertexIndex(column, row));
            const uint16_t topRight = static_cast<uint16_t>(vertexIndex(column + 1, row));
            const uint16_t bottomLeft = static_cast<uint16_t>(vertexIndex(column, row + 1));
            const uint16_t bottomRight = static_cast<uint16_t>(vertexIndex(column + 1, row + 1));
            indices.push_back(topLeft);
            indices.push_back(bottomLeft);
            indices.push_back(bottomRight);
            indices.push_back(topLeft);
            indices.push_back(bottomRight);
            indices.push_back(topRight);
        }
    }
    terrain.indexCount = static_cast<GLsizei>(indices.size());
    glGenBuffers(1, &terrain.vertexBuffer);
    glBindBuffer(GL_ARRAY_BUFFER, terrain.vertexBuffer);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertices.size() * sizeof(Vertex)), vertices.data(), GL_STATIC_DRAW);
    glGenBuffers(1, &terrain.indexBuffer);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, terrain.indexBuffer);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(indices.size() * sizeof(uint16_t)), indices.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    return terrain;
}

// --- The register combiners

// The pixel pipeline: modulate texture 0 with the vertex colour in the combiners. The wasteful set-up enables eight
// general stages, stages 0 to 6 writing GL_DISCARD_NV (dead: only the last stage's SPARE0 reaches the final combiner);
// the minimal one enables a single stage. The final combiner outputs SPARE0's colour and alpha.
void SetUpCombiners(bool minimal)
{
    const int stageCount = minimal ? 1 : 8;
    glEnable(GL_REGISTER_COMBINERS_NV);
    glCombinerParameteriNV(GL_NUM_GENERAL_COMBINERS_NV, stageCount);
    for (int stage = 0; stage < stageCount; stage++) {
        const auto combiner = static_cast<GLenum>(GL_COMBINER0_NV + stage);
        const GLenum output = stage == stageCount - 1 ? GL_SPARE0_NV : GL_DISCARD_NV;
        glCombinerInputNV(combiner, GL_RGB, GL_VARIABLE_A_NV, GL_TEXTURE0_ARB, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
        glCombinerInputNV(combiner, GL_RGB, GL_VARIABLE_B_NV, GL_PRIMARY_COLOR_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
        glCombinerInputNV(combiner, GL_RGB, GL_VARIABLE_C_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
        glCombinerInputNV(combiner, GL_RGB, GL_VARIABLE_D_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
        glCombinerOutputNV(combiner, GL_RGB, GL_DISCARD_NV, GL_DISCARD_NV, output, GL_NONE, GL_NONE, GL_FALSE, GL_FALSE, GL_FALSE);
        glCombinerInputNV(combiner, GL_ALPHA, GL_VARIABLE_A_NV, GL_TEXTURE0_ARB, GL_UNSIGNED_IDENTITY_NV, GL_ALPHA);
        glCombinerInputNV(combiner, GL_ALPHA, GL_VARIABLE_B_NV, GL_PRIMARY_COLOR_NV, GL_UNSIGNED_IDENTITY_NV, GL_ALPHA);
        glCombinerInputNV(combiner, GL_ALPHA, GL_VARIABLE_C_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_ALPHA);
        glCombinerInputNV(combiner, GL_ALPHA, GL_VARIABLE_D_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_ALPHA);
        glCombinerOutputNV(combiner, GL_ALPHA, GL_DISCARD_NV, GL_DISCARD_NV, output, GL_NONE, GL_NONE, GL_FALSE, GL_FALSE, GL_FALSE);
    }
    for (GLenum variable : {GL_VARIABLE_A_NV, GL_VARIABLE_B_NV, GL_VARIABLE_C_NV, GL_VARIABLE_E_NV, GL_VARIABLE_F_NV})
        glFinalCombinerInputNV(variable, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glFinalCombinerInputNV(GL_VARIABLE_D_NV, GL_SPARE0_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glFinalCombinerInputNV(GL_VARIABLE_G_NV, GL_SPARE0_NV, GL_UNSIGNED_IDENTITY_NV, GL_ALPHA);
}

// --- The scene

void SetUpCamera()
{
    const float aspect = static_cast<float>(WIDTH) / HEIGHT;
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-0.55 * aspect, 0.55 * aspect, -0.55, 0.55, 0.8, 40.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glTranslatef(0.0f, -1.15f, -4.2f);
    glRotatef(22.0f, 1.0f, 0.0f, 0.0f);
}

void SetAnisotropy(GLuint texture, bool disabled)
{
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, disabled ? 1.0f : 8.0f);
}

void DrawFloor(GLuint texture)
{
    glDisable(GL_VERTEX_PROGRAM_ARB);
    glBindTexture(GL_TEXTURE_2D, texture);
    glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
    glBegin(GL_QUADS);
    glTexCoord2f(0.0f, 0.0f);
    glVertex3f(-6.0f, 0.0f, 1.5f);
    glTexCoord2f(8.0f, 0.0f);
    glVertex3f(6.0f, 0.0f, 1.5f);
    glTexCoord2f(8.0f, 6.0f);
    glVertex3f(6.0f, 0.0f, -8.0f);
    glTexCoord2f(0.0f, 6.0f);
    glVertex3f(-6.0f, 0.0f, -8.0f);
    glEnd();
}

void DrawTerrain(const Terrain &terrain, GLuint program)
{
    glEnable(GL_VERTEX_PROGRAM_ARB);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, program);
    glBindBuffer(GL_ARRAY_BUFFER, terrain.vertexBuffer);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, terrain.indexBuffer);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glVertexPointer(3, GL_FLOAT, sizeof(Vertex), reinterpret_cast<const void *>(offsetof(Vertex, position)));
    glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(Vertex), reinterpret_cast<const void *>(offsetof(Vertex, color)));
    glTexCoordPointer(2, GL_FLOAT, sizeof(Vertex), reinterpret_cast<const void *>(offsetof(Vertex, texcoord)));
    glDrawElements(GL_TRIANGLES, terrain.indexCount, GL_UNSIGNED_SHORT, nullptr);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, 0);
    glDisable(GL_VERTEX_PROGRAM_ARB);
}

// --- Overlay and fix panel

void DrawNumbers(gl::TextFont *font, const gl::FrameReport &report)
{
    (void)font;
    perf_meter::DrawFrameMeter(report, xodk::profile::GetFrameBudget(), "NV2A PIPELINE");
}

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

void DrawFixes(std::span<const ui::Field> fields, ui::FormState &form)
{
    constexpr float PANEL_WIDTH = 540.0f;
    constexpr float ROW_HEIGHT = 32.0f;
    const ui::Rect screen = ui::GetScreenArea();
    const float height = 96.0f + ROW_HEIGHT * static_cast<float>(fields.size());
    ui::Panel panel = ui::DrawPanel(ui::Rect{screen.w - PANEL_WIDTH - 16.0f, screen.h - height - 16.0f, PANEL_WIDTH, height}, 12.0f);
    ui::DrawPanelHeading(panel, "Fix");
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
        std::printf("nv2a_pipeline: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_Window *window = SDL_CreateWindow("NV2A pipeline", WIDTH, HEIGHT, SDL_WINDOW_OPENGL);
    SDL_GLContext context = window != nullptr ? SDL_GL_CreateContext(window) : nullptr;
    if (context == nullptr || !ui::OpenOverlay()) {
        std::printf("nv2a_pipeline: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_SetSwapInterval(1);
    const GLuint texture = MakeFloorTexture();
    const Terrain terrain = MakeTerrain();
    const GLuint longProgram = LoadProgram(BuildVertexProgram(LONG_CHAIN_INSTRUCTIONS));
    const GLuint shortProgramObject = LoadProgram(BuildVertexProgram(0));
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glClearColor(0.06f, 0.08f, 0.12f, 1.0f);
    SetUpCombiners(minimalCombiner);
    SetAnisotropy(texture, anisotropyOff);
    glProgramEnvParameter4fARB(GL_VERTEX_PROGRAM_ARB, 0, 0.02f, 0.02f, 0.02f, 0.0f);
    glProgramEnvParameter4fARB(GL_VERTEX_PROGRAM_ARB, 1, 0.15f, 0.15f, 0.15f, 0.0f);
    gl::TextFont *font = gl::CreateTextFont();
    gl::FrameStatistics *statistics = gl::CreateFrameStatistics({.reportSeconds = 1.0f, .name = "nv2a_pipeline"});
    const std::array<ui::Field, 3> fields = {
        ui::Field{.kind = ui::FieldKind::SWITCH, .label = "Short program", .on = &shortProgram},
        ui::Field{.kind = ui::FieldKind::SWITCH, .label = "Minimal combiner", .on = &minimalCombiner},
        ui::Field{.kind = ui::FieldKind::SWITCH, .label = "Anisotropy off", .on = &anisotropyOff},
    };
    ui::FormState form;
    GLint longSlots = 0;
    GLint shortSlots = 0;
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, longProgram);
    glGetProgramivARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_NATIVE_INSTRUCTIONS_ARB, &longSlots);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, shortProgramObject);
    glGetProgramivARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_NATIVE_INSTRUCTIONS_ARB, &shortSlots);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, 0);
    std::printf("nv2a_pipeline: ready (long program %d slots, short %d slots)\n", longSlots, shortSlots);
    std::fflush(stdout);

    bool running = true;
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
                    if (ui::PressForm(fields, form, *button).result == ui::FormResult::CHANGED) {
                        SetUpCombiners(minimalCombiner);
                        SetAnisotropy(texture, anisotropyOff);
                        std::printf("nv2a_pipeline: short program %s, minimal combiner %s, anisotropy off %s\n",
                                    shortProgram ? "on" : "off", minimalCombiner ? "on" : "off", anisotropyOff ? "on" : "off");
                        std::fflush(stdout);
                    }
                }
            }
        }
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        SetUpCamera();
        glBindTexture(GL_TEXTURE_2D, texture);
        {
            XODK_PROFILE_SCOPE("floor");
            gl::BeginPass(statistics, "floor");
            DrawFloor(texture);
            gl::EndPass(statistics);
        }
        {
            XODK_PROFILE_SCOPE("terrain");
            gl::BeginPass(statistics, "terrain");
            DrawTerrain(terrain, shortProgram ? shortProgramObject : longProgram);
            gl::EndPass(statistics);
        }
        ui::BeginFrame();
        DrawNumbers(font, gl::GetLastFrameReport(statistics));
        DrawFixes(fields, form);
        ui::EndFrame();
        static_cast<void>(gl::EndFrame(statistics));
        SDL_GL_SwapWindow(window);
    }
    glDeleteProgramsARB(1, &longProgram);
    glDeleteProgramsARB(1, &shortProgramObject);
    glDeleteBuffers(1, &terrain.indexBuffer);
    glDeleteBuffers(1, &terrain.vertexBuffer);
    glDeleteTextures(1, &texture);
    gl::DestroyFrameStatistics(statistics);
    gl::DestroyTextFont(font);
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
