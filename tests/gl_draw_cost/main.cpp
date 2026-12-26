// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What an OpenGL draw costs the processor: each pattern draws the same small mesh many times in a frame with the state
// changes titles make between draws (a matrix, a texture, a texture environment, blending, vertex program constants or
// programs, register combiner constants, a title's whole mix), and immediate mode, client arrays, buffer arrays and
// long index lists. For each it logs the processor's cycles and microseconds a draw (the state calls and the draw,
// timed with the Pentium III's time stamp counter), the push buffer bytes a draw, and the time spent waiting for the
// GPU to make room (gpu::GetPushBufferStatistics), which is the GPU's time and is left out of the processor's. In xemu
// only the ratios mean something; the console gives the real cost.
//
// Lines: "gl_draw_cost: RESULT <pattern> <cycles> <microseconds> <bytes> <wait microseconds>" per pattern (all a
// draw), and a PASS line per pattern when it ran without a GL error.

#include <GL/gl.h>
#include <GL/glext.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <utility>
#include <xodk.hpp>
#include <vector>

#include "test_status.hpp"

namespace status = tests::status;
using namespace xodk::graphics;
namespace math = xodk::math;
using Clock = std::chrono::steady_clock;

namespace {

constexpr int WIDTH = 640;
constexpr int HEIGHT = 480;
// The draws of a small-mesh pattern in one measured frame, the frames measured (the fastest counts), and the draws of a
// long-index pattern.
constexpr int DRAWS = 1000;
constexpr int FRAMES = 5;
constexpr int LONG_DRAWS = 100;
// The cells the draws spread over: 40 x 25 of 16 pixels.
constexpr int CELL_COLUMNS = 40;
constexpr int CELL = 16;

int passed = 0;
int failed = 0;

void Report(bool ok, const char *check, const char *detail = "")
{
    if (ok)
        passed++;
    else
        failed++;
    status::Report(ok ? status::Verdict::PASS : status::Verdict::FAIL, "gl_draw_cost: %s %s (%s)\n", ok ? "PASS" : "FAIL", check, detail);
}

uint64_t TimeStamp()
{
    return __builtin_ia32_rdtsc();
}

// --- The processor's clock

// Time stamp counts a microsecond, measured against the steady clock over a quarter of a second.
double CyclesPerMicrosecond()
{
    Clock::time_point start = Clock::now();
    uint64_t startStamp = TimeStamp();
    while (Clock::now() - start < std::chrono::milliseconds(250)) {
        // Waits out the quarter second.
    }
    uint64_t cycles = TimeStamp() - startStamp;
    auto microseconds = static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count());
    return static_cast<double>(cycles) / microseconds;
}

// --- The meshes: a cube (24 corners, 36 indices) and a grid of 32 x 32 quads (1089 corners, 6144 indices)

struct Vertex {
    float position[3];
    float normal[3];
    uint8_t color[4];
    float textureCoordinates[2];
};

std::vector<Vertex> cubeVertices;
std::vector<uint16_t> cubeIndices;
// The cube's triangles' corners in order, for the draws without indices.
std::vector<Vertex> cubeTriangles;
std::vector<Vertex> gridVertices;
std::vector<uint16_t> gridIndices;

void BuildCube()
{
    // Each face: its normal axis and sign, and two axes across it.
    for (int face = 0; face < 6; face++) {
        int axis = face / 2;
        float sign = face % 2 == 0 ? 1.0f : -1.0f;
        int across = (axis + 1) % 3;
        int up = (axis + 2) % 3;
        auto base = static_cast<uint16_t>(cubeVertices.size());
        for (int corner = 0; corner < 4; corner++) {
            Vertex vertex{};
            vertex.position[axis] = 0.5f * sign;
            vertex.position[across] = corner == 1 || corner == 2 ? 0.5f : -0.5f;
            vertex.position[up] = corner >= 2 ? 0.5f : -0.5f;
            vertex.normal[axis] = sign;
            vertex.color[0] = static_cast<uint8_t>(80 + face * 30);
            vertex.color[1] = static_cast<uint8_t>(200 - face * 20);
            vertex.color[2] = 160;
            vertex.color[3] = 255;
            vertex.textureCoordinates[0] = corner == 1 || corner == 2 ? 1.0f : 0.0f;
            vertex.textureCoordinates[1] = corner >= 2 ? 1.0f : 0.0f;
            cubeVertices.push_back(vertex);
        }
        const int order[6] = {0, 1, 2, 0, 2, 3};
        for (int index : order)
            cubeIndices.push_back(static_cast<uint16_t>(base + index));
    }
    for (uint16_t index : cubeIndices)
        cubeTriangles.push_back(cubeVertices[index]);
}

void BuildGrid()
{
    constexpr int SIDE = 32;
    for (int row = 0; row <= SIDE; row++) {
        for (int column = 0; column <= SIDE; column++) {
            Vertex vertex{};
            vertex.position[0] = static_cast<float>(column) / SIDE - 0.5f;
            vertex.position[1] = static_cast<float>(row) / SIDE - 0.5f;
            vertex.normal[2] = 1.0f;
            vertex.color[0] = static_cast<uint8_t>(column * 8);
            vertex.color[1] = static_cast<uint8_t>(row * 8);
            vertex.color[2] = 128;
            vertex.color[3] = 255;
            vertex.textureCoordinates[0] = static_cast<float>(column) / SIDE;
            vertex.textureCoordinates[1] = static_cast<float>(row) / SIDE;
            gridVertices.push_back(vertex);
        }
    }
    for (int row = 0; row < SIDE; row++) {
        for (int column = 0; column < SIDE; column++) {
            auto corner = static_cast<uint16_t>(row * (SIDE + 1) + column);
            auto above = static_cast<uint16_t>(corner + SIDE + 1);
            const uint16_t quad[6] = {corner, static_cast<uint16_t>(corner + 1), static_cast<uint16_t>(above + 1), corner,
                                      static_cast<uint16_t>(above + 1), above};
            gridIndices.insert(gridIndices.end(), quad, quad + 6);
        }
    }
}

// --- GL objects

GLuint cubeBuffer = 0;
GLuint triangleBuffer = 0;
GLuint gridBuffer = 0;
GLuint gridIndexBuffer = 0;
GLuint textures[4] = {};
// A program reading its transform from program.env[0..3], one that also tints by program.env[4], one reading
// state.matrix.mvp, and a title's: sixteen environment parameters.
GLuint environmentProgram = 0;
GLuint tintProgram = 0;
GLuint stateMatrixProgram = 0;
GLuint titleProgram = 0;

const char *const ENVIRONMENT_PROGRAM = "!!ARBvp1.0\n"
                                        "PARAM transform[4] = { program.env[0..3] };\n"
                                        "DP4 result.position.x, transform[0], vertex.position;\n"
                                        "DP4 result.position.y, transform[1], vertex.position;\n"
                                        "DP4 result.position.z, transform[2], vertex.position;\n"
                                        "DP4 result.position.w, transform[3], vertex.position;\n"
                                        "MOV result.color, vertex.color;\n"
                                        "MOV result.texcoord[0], vertex.texcoord[0];\n"
                                        "END\n";

const char *const TINT_PROGRAM = "!!ARBvp1.0\n"
                                 "PARAM transform[4] = { program.env[0..3] };\n"
                                 "PARAM tint = program.env[4];\n"
                                 "DP4 result.position.x, transform[0], vertex.position;\n"
                                 "DP4 result.position.y, transform[1], vertex.position;\n"
                                 "DP4 result.position.z, transform[2], vertex.position;\n"
                                 "DP4 result.position.w, transform[3], vertex.position;\n"
                                 "MUL result.color, vertex.color, tint;\n"
                                 "MOV result.texcoord[0], vertex.texcoord[0];\n"
                                 "END\n";

const char *const STATE_MATRIX_PROGRAM = "!!ARBvp1.0\n"
                                         "PARAM transform[4] = { state.matrix.mvp };\n"
                                         "DP4 result.position.x, transform[0], vertex.position;\n"
                                         "DP4 result.position.y, transform[1], vertex.position;\n"
                                         "DP4 result.position.z, transform[2], vertex.position;\n"
                                         "DP4 result.position.w, transform[3], vertex.position;\n"
                                         "MOV result.color, vertex.color;\n"
                                         "MOV result.texcoord[0], vertex.texcoord[0];\n"
                                         "END\n";

// A title's program: a view-projection and a model matrix, a light, a tint, a fog distance and texture scales.
const char *const TITLE_PROGRAM = "!!ARBvp1.0\n"
                                  "PARAM viewProjection[4] = { program.env[0..3] };\n"
                                  "PARAM model[4] = { program.env[4..7] };\n"
                                  "PARAM light = program.env[8];\n"
                                  "PARAM tint = program.env[9];\n"
                                  "PARAM fogScale = program.env[10];\n"
                                  "PARAM textureScale = program.env[11];\n"
                                  "PARAM extra[4] = { program.env[12..15] };\n"
                                  "TEMP world, normal, shade;\n"
                                  "DP4 world.x, model[0], vertex.position;\n"
                                  "DP4 world.y, model[1], vertex.position;\n"
                                  "DP4 world.z, model[2], vertex.position;\n"
                                  "DP4 world.w, model[3], vertex.position;\n"
                                  "DP4 result.position.x, viewProjection[0], world;\n"
                                  "DP4 result.position.y, viewProjection[1], world;\n"
                                  "DP4 result.position.z, viewProjection[2], world;\n"
                                  "DP4 result.position.w, viewProjection[3], world;\n"
                                  "DP3 normal.x, model[0], vertex.normal;\n"
                                  "DP3 normal.y, model[1], vertex.normal;\n"
                                  "DP3 normal.z, model[2], vertex.normal;\n"
                                  "DP3 shade.x, normal, light;\n"
                                  "MAX shade.x, shade.x, extra[0].x;\n"
                                  "MUL shade, vertex.color, shade.x;\n"
                                  "MUL result.color, shade, tint;\n"
                                  "MUL result.texcoord[0], vertex.texcoord[0], textureScale;\n"
                                  "MAD result.texcoord[1], vertex.texcoord[0], extra[1], extra[2];\n"
                                  "MUL result.fogcoord.x, world.z, fogScale.x;\n"
                                  "END\n";

GLuint LoadProgram(const char *text)
{
    GLuint name = 0;
    glGenProgramsARB(1, &name);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, name);
    glProgramStringARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_FORMAT_ASCII_ARB, static_cast<GLsizei>(std::strlen(text)), text);
    GLint errorPosition = -1;
    glGetIntegerv(GL_PROGRAM_ERROR_POSITION_ARB, &errorPosition);
    char detail[160];
    std::snprintf(detail, sizeof(detail), "error position %d: %s", errorPosition, reinterpret_cast<const char *>(glGetString(GL_PROGRAM_ERROR_STRING_ARB)));
    Report(errorPosition == -1, "a program loads", detail);
    return name;
}

GLuint MakeBuffer(GLenum target, const void *data, size_t bytes)
{
    GLuint name = 0;
    glGenBuffers(1, &name);
    glBindBuffer(target, name);
    glBufferData(target, static_cast<GLsizeiptr>(bytes), data, GL_STATIC_DRAW);
    glBindBuffer(target, 0);
    return name;
}

// Four 32 x 32 textures of a checker of two colours each.
void MakeTextures()
{
    glGenTextures(4, textures);
    std::vector<uint8_t> texels(32 * 32 * 4);
    for (int texture = 0; texture < 4; texture++) {
        for (int texel = 0; texel < 32 * 32; texel++) {
            bool light = ((texel % 32) / 4 + (texel / 32) / 4) % 2 == 0;
            texels[texel * 4 + 0] = static_cast<uint8_t>(light ? 255 : 60 * texture);
            texels[texel * 4 + 1] = static_cast<uint8_t>(light ? 255 - 40 * texture : 80);
            texels[texel * 4 + 2] = static_cast<uint8_t>(light ? 200 : 40);
            texels[texel * 4 + 3] = 255;
        }
        glBindTexture(GL_TEXTURE_2D, textures[texture]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 32, 32, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels.data());
    }
    glBindTexture(GL_TEXTURE_2D, 0);
}

void MakeObjects()
{
    cubeBuffer = MakeBuffer(GL_ARRAY_BUFFER, cubeVertices.data(), cubeVertices.size() * sizeof(Vertex));
    triangleBuffer = MakeBuffer(GL_ARRAY_BUFFER, cubeTriangles.data(), cubeTriangles.size() * sizeof(Vertex));
    gridBuffer = MakeBuffer(GL_ARRAY_BUFFER, gridVertices.data(), gridVertices.size() * sizeof(Vertex));
    gridIndexBuffer = MakeBuffer(GL_ELEMENT_ARRAY_BUFFER, gridIndices.data(), gridIndices.size() * sizeof(uint16_t));
    MakeTextures();
    environmentProgram = LoadProgram(ENVIRONMENT_PROGRAM);
    tintProgram = LoadProgram(TINT_PROGRAM);
    stateMatrixProgram = LoadProgram(STATE_MATRIX_PROGRAM);
    titleProgram = LoadProgram(TITLE_PROGRAM);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, 0);
}

// --- Matrices

math::Matrix4 projection;
// Each draw's model-view matrix, the projection times it as rows (what the programs' DP4s read from program.env), and
// it as rows, made before the draws so that the draws time the GL alone.
math::Matrix4 cellMatrices[DRAWS];
math::Matrix4 cellRows[DRAWS];
math::Matrix4 modelRows[DRAWS];
math::Matrix4 projectionRows;

// The model-view matrix of draw number draw: a cube of 10 pixels in its cell, turned a little.
math::Matrix4 CellMatrix(int draw)
{
    int cell = draw % (CELL_COLUMNS * (HEIGHT / CELL - 5));
    math::Vector3 offset = {static_cast<float>((cell % CELL_COLUMNS) * CELL + CELL / 2), static_cast<float>((cell / CELL_COLUMNS) * CELL + CELL / 2),
                            0.0f};
    math::Matrix4 turn = math::MakeRotation(math::Vector3{0.6f, 0.8f, 0.0f}, 0.5f + 0.01f * static_cast<float>(draw % 7));
    return math::MakeTranslation(offset) * turn * math::MakeScaling(math::Vector3{10.0f, 10.0f, 10.0f});
}

void MakeMatrices()
{
    projection = math::MakeOrthographic(0.0f, static_cast<float>(WIDTH), 0.0f, static_cast<float>(HEIGHT), -100.0f, 100.0f);
    projectionRows = math::Transpose(projection);
    for (int draw = 0; draw < DRAWS; draw++) {
        cellMatrices[draw] = CellMatrix(draw);
        cellRows[draw] = math::Transpose(projection * cellMatrices[draw]);
        modelRows[draw] = math::Transpose(cellMatrices[draw]);
    }
}

void LoadCellMatrix(int draw)
{
    glLoadMatrixf(cellMatrices[draw].Data());
}

void SetEnvironmentRows(int first, const float rows[16])
{
    for (int row = 0; row < 4; row++)
        glProgramEnvParameter4fvARB(GL_VERTEX_PROGRAM_ARB, static_cast<GLuint>(first + row), rows + row * 4);
}

// --- The arrays

void PointAt(GLuint buffer)
{
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    const char *base = nullptr;
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_NORMAL_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glVertexPointer(3, GL_FLOAT, sizeof(Vertex), base + offsetof(Vertex, position));
    glNormalPointer(GL_FLOAT, sizeof(Vertex), base + offsetof(Vertex, normal));
    glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(Vertex), base + offsetof(Vertex, color));
    glTexCoordPointer(2, GL_FLOAT, sizeof(Vertex), base + offsetof(Vertex, textureCoordinates));
}

void PointAtClientMemory(const Vertex *vertices)
{
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_NORMAL_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glVertexPointer(3, GL_FLOAT, sizeof(Vertex), vertices->position);
    glNormalPointer(GL_FLOAT, sizeof(Vertex), vertices->normal);
    glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(Vertex), vertices->color);
    glTexCoordPointer(2, GL_FLOAT, sizeof(Vertex), vertices->textureCoordinates);
}

void DisableArrays()
{
    glDisableClientState(GL_VERTEX_ARRAY);
    glDisableClientState(GL_NORMAL_ARRAY);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
}

void DrawCube()
{
    glDrawRangeElements(GL_TRIANGLES, 0, static_cast<GLuint>(cubeVertices.size() - 1), static_cast<GLsizei>(cubeIndices.size()), GL_UNSIGNED_SHORT,
                        cubeIndices.data());
}

// --- The state each pattern starts from and leaves

void BeginFixedFunction()
{
    glMatrixMode(GL_PROJECTION);
    glLoadMatrixf(projection.Data());
    glMatrixMode(GL_MODELVIEW);
    LoadCellMatrix(0);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, textures[0]);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    PointAt(cubeBuffer);
}

void EndFixedFunction()
{
    DisableArrays();
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_BLEND);
    glDepthFunc(GL_LESS);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glBindTexture(GL_TEXTURE_2D, 0);
}

void BeginProgram(GLuint program)
{
    BeginFixedFunction();
    glEnable(GL_VERTEX_PROGRAM_ARB);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, program);
    SetEnvironmentRows(0, cellRows[0].Data());
    const float white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    glProgramEnvParameter4fvARB(GL_VERTEX_PROGRAM_ARB, 4, white);
}

void EndProgram()
{
    glDisable(GL_VERTEX_PROGRAM_ARB);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, 0);
    EndFixedFunction();
}

// Two general combiners with their own constants: spare0 = texture 0 x primary colour, then spare0 x constant 0 +
// constant 1; the final combiner passes spare0.
void BeginCombiners()
{
    glEnable(GL_REGISTER_COMBINERS_NV);
    glEnable(GL_PER_STAGE_CONSTANTS_NV);
    glCombinerParameteriNV(GL_NUM_GENERAL_COMBINERS_NV, 2);
    glCombinerInputNV(GL_COMBINER0_NV, GL_RGB, GL_VARIABLE_A_NV, GL_TEXTURE0_ARB, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glCombinerInputNV(GL_COMBINER0_NV, GL_RGB, GL_VARIABLE_B_NV, GL_PRIMARY_COLOR_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glCombinerOutputNV(GL_COMBINER0_NV, GL_RGB, GL_SPARE0_NV, GL_DISCARD_NV, GL_DISCARD_NV, GL_NONE, GL_NONE, GL_FALSE, GL_FALSE, GL_FALSE);
    glCombinerInputNV(GL_COMBINER1_NV, GL_RGB, GL_VARIABLE_A_NV, GL_SPARE0_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glCombinerInputNV(GL_COMBINER1_NV, GL_RGB, GL_VARIABLE_B_NV, GL_CONSTANT_COLOR0_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glCombinerInputNV(GL_COMBINER1_NV, GL_RGB, GL_VARIABLE_C_NV, GL_CONSTANT_COLOR1_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glCombinerInputNV(GL_COMBINER1_NV, GL_RGB, GL_VARIABLE_D_NV, GL_ZERO, GL_UNSIGNED_INVERT_NV, GL_RGB);
    glCombinerOutputNV(GL_COMBINER1_NV, GL_RGB, GL_DISCARD_NV, GL_DISCARD_NV, GL_SPARE0_NV, GL_NONE, GL_NONE, GL_FALSE, GL_FALSE, GL_FALSE);
    glFinalCombinerInputNV(GL_VARIABLE_A_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glFinalCombinerInputNV(GL_VARIABLE_B_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glFinalCombinerInputNV(GL_VARIABLE_C_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glFinalCombinerInputNV(GL_VARIABLE_D_NV, GL_SPARE0_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glFinalCombinerInputNV(GL_VARIABLE_G_NV, GL_PRIMARY_COLOR_NV, GL_UNSIGNED_IDENTITY_NV, GL_ALPHA);
}

void EndCombiners()
{
    glDisable(GL_PER_STAGE_CONSTANTS_NV);
    glDisable(GL_REGISTER_COMBINERS_NV);
}

// A colour that changes with the draw.
void DrawColor(int draw, float color[4])
{
    color[0] = 0.5f + 0.5f * static_cast<float>(draw % 5) / 4.0f;
    color[1] = 0.5f + 0.5f * static_cast<float>(draw % 3) / 2.0f;
    color[2] = 0.8f;
    color[3] = 1.0f;
}

// --- The patterns

void DrawSame(int /*draw*/)
{
    DrawCube();
}

void DrawWithMatrix(int draw)
{
    LoadCellMatrix(draw);
    DrawCube();
}

void DrawWithTexture(int draw)
{
    LoadCellMatrix(draw);
    glBindTexture(GL_TEXTURE_2D, textures[draw % 2]);
    DrawCube();
}

void DrawWithEnvironment(int draw)
{
    LoadCellMatrix(draw);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, draw % 2 == 0 ? GL_MODULATE : GL_ADD);
    DrawCube();
}

void DrawWithBlend(int draw)
{
    LoadCellMatrix(draw);
    if (draw % 2 == 0)
        glEnable(GL_BLEND);
    else
        glDisable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDepthFunc(draw % 2 == 0 ? GL_LEQUAL : GL_LESS);
    DrawCube();
}

void DrawWithProgramConstants(int draw)
{
    SetEnvironmentRows(0, cellRows[draw].Data());
    DrawCube();
}

void DrawWithProgramSwitch(int draw)
{
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, draw % 2 == 0 ? environmentProgram : tintProgram);
    SetEnvironmentRows(0, cellRows[draw].Data());
    DrawCube();
}

// One of three register combiner wirings, sent whole as titles send them before each pass: the texture times the
// primary colour, the texture alone, or the texture times the constant.
void WireCombiners(int wiring)
{
    static const GLenum SECOND_INPUTS[3] = {GL_PRIMARY_COLOR_NV, GL_ZERO, GL_CONSTANT_COLOR0_NV};
    glCombinerParameteriNV(GL_NUM_GENERAL_COMBINERS_NV, 2);
    GLenum mapping = SECOND_INPUTS[wiring] == GL_ZERO ? GL_UNSIGNED_INVERT_NV : GL_UNSIGNED_IDENTITY_NV;
    glCombinerInputNV(GL_COMBINER0_NV, GL_RGB, GL_VARIABLE_A_NV, GL_TEXTURE0_ARB, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glCombinerInputNV(GL_COMBINER0_NV, GL_RGB, GL_VARIABLE_B_NV, SECOND_INPUTS[wiring], mapping, GL_RGB);
    glCombinerOutputNV(GL_COMBINER0_NV, GL_RGB, GL_SPARE0_NV, GL_DISCARD_NV, GL_DISCARD_NV, GL_NONE, GL_NONE, GL_FALSE, GL_FALSE, GL_FALSE);
    glCombinerInputNV(GL_COMBINER1_NV, GL_RGB, GL_VARIABLE_A_NV, GL_SPARE0_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glCombinerInputNV(GL_COMBINER1_NV, GL_RGB, GL_VARIABLE_B_NV, GL_CONSTANT_COLOR0_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glCombinerInputNV(GL_COMBINER1_NV, GL_RGB, GL_VARIABLE_C_NV, GL_CONSTANT_COLOR1_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glCombinerInputNV(GL_COMBINER1_NV, GL_RGB, GL_VARIABLE_D_NV, GL_ZERO, GL_UNSIGNED_INVERT_NV, GL_RGB);
    glCombinerOutputNV(GL_COMBINER1_NV, GL_RGB, GL_DISCARD_NV, GL_DISCARD_NV, GL_SPARE0_NV, GL_NONE, GL_NONE, GL_FALSE, GL_FALSE, GL_FALSE);
    glFinalCombinerInputNV(GL_VARIABLE_D_NV, GL_SPARE0_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glFinalCombinerInputNV(GL_VARIABLE_G_NV, GL_PRIMARY_COLOR_NV, GL_UNSIGNED_IDENTITY_NV, GL_ALPHA);
}

// A title's passes in turn: three register combiner wirings, each sent whole, and a fixed-function draw between them.
void DrawCombinerWirings(int draw)
{
    LoadCellMatrix(draw);
    int pass = draw % 4;
    if (pass == 3) {
        glDisable(GL_REGISTER_COMBINERS_NV);
    } else {
        glEnable(GL_REGISTER_COMBINERS_NV);
        WireCombiners(pass);
    }
    DrawCube();
}

void DrawWithCombinerConstants(int draw)
{
    LoadCellMatrix(draw);
    float color[4];
    DrawColor(draw, color);
    const float offset[4] = {0.05f, 0.0f, 0.1f * static_cast<float>(draw % 2), 0.0f};
    glCombinerStageParameterfvNV(GL_COMBINER1_NV, GL_CONSTANT_COLOR0_NV, color);
    glCombinerStageParameterfvNV(GL_COMBINER1_NV, GL_CONSTANT_COLOR1_NV, offset);
    DrawCube();
}

// A title's draw: four textures (two sets taking turns), sixteen environment parameters, four combiner constants and
// the fog colour, as a renderer that sets everything per draw sends them.
void DrawTitleMix(int draw)
{
    int set = draw % 2;
    for (int unit = 0; unit < 4; unit++) {
        glActiveTexture(static_cast<GLenum>(GL_TEXTURE0 + unit));
        glBindTexture(GL_TEXTURE_2D, textures[(unit + set) % 4]);
    }
    glActiveTexture(GL_TEXTURE0);
    SetEnvironmentRows(0, projectionRows.Data());
    SetEnvironmentRows(4, modelRows[draw].Data());
    float color[4];
    DrawColor(draw, color);
    const float light[4] = {0.3f, 0.5f, 0.8f, 0.0f};
    const float fogScale[4] = {0.001f, 0.0f, 0.0f, 0.0f};
    const float textureScale[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    const float extra[4] = {0.2f, 0.5f, 0.25f, 0.0f};
    glProgramEnvParameter4fvARB(GL_VERTEX_PROGRAM_ARB, 8, light);
    glProgramEnvParameter4fvARB(GL_VERTEX_PROGRAM_ARB, 9, color);
    glProgramEnvParameter4fvARB(GL_VERTEX_PROGRAM_ARB, 10, fogScale);
    glProgramEnvParameter4fvARB(GL_VERTEX_PROGRAM_ARB, 11, textureScale);
    glProgramEnvParameter4fvARB(GL_VERTEX_PROGRAM_ARB, 12, extra);
    glProgramEnvParameter4fvARB(GL_VERTEX_PROGRAM_ARB, 13, extra);
    const float sun[4] = {0.9f, 0.8f, 0.6f, 1.0f};
    const float ambient[4] = {0.2f, 0.25f, 0.3f, 1.0f};
    glCombinerStageParameterfvNV(GL_COMBINER0_NV, GL_CONSTANT_COLOR0_NV, sun);
    glCombinerStageParameterfvNV(GL_COMBINER0_NV, GL_CONSTANT_COLOR1_NV, ambient);
    glCombinerStageParameterfvNV(GL_COMBINER1_NV, GL_CONSTANT_COLOR0_NV, color);
    glCombinerStageParameterfvNV(GL_COMBINER1_NV, GL_CONSTANT_COLOR1_NV, ambient);
    glFogfv(GL_FOG_COLOR, color);
    DrawCube();
}

// Batches that take turns between a vertex program with register combiners (one of three programs, two environment
// parameters, four textures, a combiner constant, a generic attribute 6) and fixed function (a matrix, a texture), each
// pointing its client arrays again before the draw, as renderers of fixed-function hardware do.
const GLuint *const ALTERNATE_PROGRAMS[3] = {&environmentProgram, &tintProgram, &titleProgram};

void PointAlternateArrays(bool program)
{
    const Vertex *vertices = cubeVertices.data();
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glVertexPointer(3, GL_FLOAT, sizeof(Vertex), vertices->position);
    glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(Vertex), vertices->color);
    glTexCoordPointer(2, GL_FLOAT, sizeof(Vertex), vertices->textureCoordinates);
    if (program) {
        glEnableClientState(GL_NORMAL_ARRAY);
        glNormalPointer(GL_FLOAT, sizeof(Vertex), vertices->normal);
        glEnableVertexAttribArrayARB(6);
        glVertexAttribPointerARB(6, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex), vertices->color);
    } else {
        glDisableClientState(GL_NORMAL_ARRAY);
        glDisableVertexAttribArrayARB(6);
    }
}

void DrawProgramFixedAlternate(int draw)
{
    bool program = draw % 2 == 0;
    if (program) {
        glEnable(GL_VERTEX_PROGRAM_ARB);
        glEnable(GL_REGISTER_COMBINERS_NV);
        glBindProgramARB(GL_VERTEX_PROGRAM_ARB, *ALTERNATE_PROGRAMS[(draw / 2) % 3]);
        float color[4];
        DrawColor(draw, color);
        glProgramEnvParameter4fvARB(GL_VERTEX_PROGRAM_ARB, 4, color);
        glProgramEnvParameter4fvARB(GL_VERTEX_PROGRAM_ARB, 9, color);
        for (int unit = 0; unit < 4; unit++) {
            glActiveTexture(static_cast<GLenum>(GL_TEXTURE0 + unit));
            glBindTexture(GL_TEXTURE_2D, textures[(unit + draw / 2) % 4]);
        }
        glActiveTexture(GL_TEXTURE0);
        glCombinerStageParameterfvNV(GL_COMBINER1_NV, GL_CONSTANT_COLOR0_NV, color);
    } else {
        glDisable(GL_VERTEX_PROGRAM_ARB);
        glDisable(GL_REGISTER_COMBINERS_NV);
        LoadCellMatrix(draw);
        glBindTexture(GL_TEXTURE_2D, textures[draw % 4]);
    }
    PointAlternateArrays(program);
    DrawCube();
}

// A model's stages as a title draws them: a program-lit first stage, then a fixed-function stage on the same matrix.
void DrawProgramFixedStages(int draw)
{
    bool program = draw % 2 == 0;
    if (program) {
        LoadCellMatrix(draw / 2);
        glEnable(GL_VERTEX_PROGRAM_ARB);
        glBindProgramARB(GL_VERTEX_PROGRAM_ARB, stateMatrixProgram);
    } else {
        glDisable(GL_VERTEX_PROGRAM_ARB);
        glBindTexture(GL_TEXTURE_2D, textures[draw % 4]);
    }
    PointAlternateArrays(program);
    DrawCube();
}

void BeginProgramFixedAlternate()
{
    BeginFixedFunction();
    BeginCombiners();
    glDisable(GL_REGISTER_COMBINERS_NV);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, titleProgram);
    SetEnvironmentRows(0, projectionRows.Data());
    SetEnvironmentRows(4, modelRows[0].Data());
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, environmentProgram);
    SetEnvironmentRows(0, cellRows[0].Data());
    for (int unit = 1; unit < 4; unit++) {
        glActiveTexture(static_cast<GLenum>(GL_TEXTURE0 + unit));
        glEnable(GL_TEXTURE_2D);
    }
    glActiveTexture(GL_TEXTURE0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void EndProgramFixedAlternate()
{
    glDisableVertexAttribArrayARB(6);
    for (int unit = 1; unit < 4; unit++) {
        glActiveTexture(static_cast<GLenum>(GL_TEXTURE0 + unit));
        glDisable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    glActiveTexture(GL_TEXTURE0);
    EndCombiners();
    EndProgram();
}

// A model animated on the CPU each frame, so in client memory: positions and normals of 3 floats padded to 16 bytes
// (for SIMD), texture coordinates packed, drawn with 16-bit indices over the whole range; the locked pattern draws
// each group of three passes inside one glLockArraysEXT, as multi-pass renderers do.
std::vector<float> modelPositions;
std::vector<float> modelNormals;
std::vector<float> modelTextureCoordinates;

void BeginModelArrays()
{
    BeginFixedFunction();
    modelPositions.assign(gridVertices.size() * 4, 0.0f);
    modelNormals.assign(gridVertices.size() * 4, 0.0f);
    modelTextureCoordinates.assign(gridVertices.size() * 2, 0.0f);
    for (size_t vertex = 0; vertex < gridVertices.size(); vertex++) {
        std::memcpy(&modelPositions[vertex * 4], gridVertices[vertex].position, sizeof(float) * 3);
        std::memcpy(&modelNormals[vertex * 4], gridVertices[vertex].normal, sizeof(float) * 3);
        std::memcpy(&modelTextureCoordinates[vertex * 2], gridVertices[vertex].textureCoordinates, sizeof(float) * 2);
    }
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glDisableClientState(GL_COLOR_ARRAY);
    glVertexPointer(3, GL_FLOAT, 16, modelPositions.data());
    glNormalPointer(GL_FLOAT, 16, modelNormals.data());
    glTexCoordPointer(2, GL_FLOAT, 0, modelTextureCoordinates.data());
}

void DrawModelArrays(int draw)
{
    LoadCellMatrix(draw);
    glDrawRangeElements(GL_TRIANGLES, 0, static_cast<GLuint>(gridVertices.size() - 1), static_cast<GLsizei>(gridIndices.size()), GL_UNSIGNED_SHORT,
                        gridIndices.data());
}

void DrawModelArraysLocked(int draw)
{
    if (draw % 3 == 0) {
        glUnlockArraysEXT();
        glLockArraysEXT(0, static_cast<GLsizei>(gridVertices.size()));
    }
    DrawModelArrays(draw);
}

void EndModelArrays()
{
    glUnlockArraysEXT();
    EndFixedFunction();
}

// A model the CPU writes for each draw, as an animated model or a particle system does: the title writes its 1 089
// vertices (positions and normals padded to 16 bytes, texture coordinates packed; 43.5 KB) each draw, either into
// client arrays, which the draw then copies into the staging ring, or straight into a stream buffer mapped with
// glMapBufferRange (unsynchronized, each draw after the last; the buffer invalidated when it wraps), which nothing copies.
std::vector<float> generatedPositions;
std::vector<float> generatedNormals;
std::vector<float> generatedTextureCoordinates;
GLuint streamBuffer = 0;
GLintptr streamOffset = 0;
constexpr GLsizeiptr STREAM_BUFFER_BYTES = 1024 * 1024;
constexpr GLintptr STREAM_ALIGNMENT = 128;

void BeginModelWritten()
{
    BeginModelArrays();
    generatedPositions = modelPositions;
    generatedNormals = modelNormals;
    generatedTextureCoordinates = modelTextureCoordinates;
}

void DrawModelWritten(int draw)
{
    std::memcpy(modelPositions.data(), generatedPositions.data(), generatedPositions.size() * sizeof(float));
    std::memcpy(modelNormals.data(), generatedNormals.data(), generatedNormals.size() * sizeof(float));
    std::memcpy(modelTextureCoordinates.data(), generatedTextureCoordinates.data(), generatedTextureCoordinates.size() * sizeof(float));
    DrawModelArrays(draw);
}

void BeginModelStream()
{
    BeginModelWritten();
    if (streamBuffer == 0) {
        glGenBuffers(1, &streamBuffer);
        glBindBuffer(GL_ARRAY_BUFFER, streamBuffer);
        glBufferData(GL_ARRAY_BUFFER, STREAM_BUFFER_BYTES, nullptr, GL_STREAM_DRAW);
    }
    glBindBuffer(GL_ARRAY_BUFFER, streamBuffer);
    streamOffset = 0;
}

void DrawModelStream(int draw)
{
    size_t positionBytes = generatedPositions.size() * sizeof(float);
    size_t normalBytes = generatedNormals.size() * sizeof(float);
    size_t coordinateBytes = generatedTextureCoordinates.size() * sizeof(float);
    auto total = static_cast<GLsizeiptr>(positionBytes + normalBytes + coordinateBytes);
    GLbitfield access = GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT | GL_MAP_INVALIDATE_RANGE_BIT;
    // Back to the start, with the buffer renamed: draws queued earlier may still read it.
    if (streamOffset == 0 || streamOffset + total > STREAM_BUFFER_BYTES) {
        streamOffset = 0;
        access = GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT;
    }
    auto *written = static_cast<uint8_t *>(glMapBufferRange(GL_ARRAY_BUFFER, streamOffset, total, access));
    if (written == nullptr)
        return;
    std::memcpy(written, generatedPositions.data(), positionBytes);
    std::memcpy(written + positionBytes, generatedNormals.data(), normalBytes);
    std::memcpy(written + positionBytes + normalBytes, generatedTextureCoordinates.data(), coordinateBytes);
    glUnmapBuffer(GL_ARRAY_BUFFER);
    auto at = [](GLintptr offset) {
        return reinterpret_cast<const void *>(offset);
    };
    glVertexPointer(3, GL_FLOAT, 16, at(streamOffset));
    glNormalPointer(GL_FLOAT, 16, at(streamOffset + static_cast<GLintptr>(positionBytes)));
    glTexCoordPointer(2, GL_FLOAT, 0, at(streamOffset + static_cast<GLintptr>(positionBytes + normalBytes)));
    streamOffset += (total + STREAM_ALIGNMENT - 1) / STREAM_ALIGNMENT * STREAM_ALIGNMENT;
    DrawModelArrays(draw);
}

void EndModelStream()
{
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    EndModelArrays();
}

void DrawImmediateQuad(int draw)
{
    LoadCellMatrix(draw);
    glBegin(GL_QUADS);
    for (int corner = 0; corner < 4; corner++) {
        const Vertex &vertex = cubeVertices[corner];
        glColor4ubv(vertex.color);
        glTexCoord2fv(vertex.textureCoordinates);
        glVertex3fv(vertex.position);
    }
    glEnd();
}

void DrawClientArrays(int draw)
{
    LoadCellMatrix(draw);
    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(cubeTriangles.size()));
}

void DrawGridIndices(int draw)
{
    LoadCellMatrix(draw);
    glDrawRangeElements(GL_TRIANGLES, 0, static_cast<GLuint>(gridVertices.size() - 1), static_cast<GLsizei>(gridIndices.size()), GL_UNSIGNED_SHORT,
                        gridIndices.data());
}

void DrawGridElementBuffer(int draw)
{
    LoadCellMatrix(draw);
    glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(gridIndices.size()), GL_UNSIGNED_SHORT, nullptr);
}

// The set-up and the end of each pattern's state.
void BeginWithTexture()
{
    BeginFixedFunction();
}

void BeginProgramConstants()
{
    BeginProgram(environmentProgram);
}

void BeginStateMatrixProgram()
{
    BeginProgram(stateMatrixProgram);
}

void BeginCombinerPattern()
{
    BeginFixedFunction();
    BeginCombiners();
}

void EndCombinerPattern()
{
    EndCombiners();
    EndFixedFunction();
}

void BeginTitleMix()
{
    BeginProgram(titleProgram);
    BeginCombiners();
    glEnable(GL_FOG);
    glFogi(GL_FOG_MODE, GL_LINEAR);
    glFogf(GL_FOG_START, 0.0f);
    glFogf(GL_FOG_END, 1.0f);
    for (int unit = 1; unit < 4; unit++) {
        glActiveTexture(static_cast<GLenum>(GL_TEXTURE0 + unit));
        glEnable(GL_TEXTURE_2D);
    }
    glActiveTexture(GL_TEXTURE0);
}

void EndTitleMix()
{
    for (int unit = 1; unit < 4; unit++) {
        glActiveTexture(static_cast<GLenum>(GL_TEXTURE0 + unit));
        glDisable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    glActiveTexture(GL_TEXTURE0);
    glDisable(GL_FOG);
    EndCombiners();
    EndProgram();
}

void BeginImmediate()
{
    BeginFixedFunction();
    DisableArrays();
}

void BeginClientArrays()
{
    BeginFixedFunction();
    PointAtClientMemory(cubeTriangles.data());
}

void BeginBufferArrays()
{
    BeginFixedFunction();
    PointAt(triangleBuffer);
}

void BeginGrid()
{
    BeginFixedFunction();
    PointAt(gridBuffer);
}

void BeginGridElementBuffer()
{
    BeginGrid();
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gridIndexBuffer);
}

// The cube's draws from a buffer without indices use DrawWithMatrix's matrix change, then this draw.
void DrawBufferArrays(int draw)
{
    DrawClientArrays(draw);
}

struct Pattern {
    const char *name;
    void (*begin)();
    void (*draw)(int draw);
    void (*end)();
    int draws;
    // The indices or vertices one draw sends, to give the cost of each.
    uint32_t elements;
};

const Pattern PATTERNS[] = {
    {"same_draw", BeginFixedFunction, DrawSame, EndFixedFunction, DRAWS, 36},
    {"model_view_matrix", BeginFixedFunction, DrawWithMatrix, EndFixedFunction, DRAWS, 36},
    {"texture_bind", BeginWithTexture, DrawWithTexture, EndFixedFunction, DRAWS, 36},
    {"texture_environment", BeginFixedFunction, DrawWithEnvironment, EndFixedFunction, DRAWS, 36},
    {"blend_and_depth", BeginFixedFunction, DrawWithBlend, EndFixedFunction, DRAWS, 36},
    {"program_constants", BeginProgramConstants, DrawWithProgramConstants, EndProgram, DRAWS, 36},
    {"program_state_matrix", BeginStateMatrixProgram, DrawWithMatrix, EndProgram, DRAWS, 36},
    {"program_switch", BeginProgramConstants, DrawWithProgramSwitch, EndProgram, DRAWS, 36},
    {"combiner_constants", BeginCombinerPattern, DrawWithCombinerConstants, EndCombinerPattern, DRAWS, 36},
    {"combiner_wirings", BeginCombinerPattern, DrawCombinerWirings, EndCombinerPattern, DRAWS, 36},
    {"title_mix", BeginTitleMix, DrawTitleMix, EndTitleMix, DRAWS, 36},
    {"program_fixed_alternate", BeginProgramFixedAlternate, DrawProgramFixedAlternate, EndProgramFixedAlternate, DRAWS, 36},
    {"program_fixed_stages", BeginProgramFixedAlternate, DrawProgramFixedStages, EndProgramFixedAlternate, DRAWS, 36},
    {"immediate_quad", BeginImmediate, DrawImmediateQuad, EndFixedFunction, DRAWS, 4},
    {"client_arrays", BeginClientArrays, DrawClientArrays, EndFixedFunction, DRAWS, 36},
    {"buffer_arrays", BeginBufferArrays, DrawBufferArrays, EndFixedFunction, DRAWS, 36},
    {"long_indices", BeginGrid, DrawGridIndices, EndFixedFunction, LONG_DRAWS, 6144},
    {"long_element_buffer", BeginGridElementBuffer, DrawGridElementBuffer, EndFixedFunction, LONG_DRAWS, 6144},
    {"model_arrays", BeginModelArrays, DrawModelArrays, EndModelArrays, LONG_DRAWS, 1089},
    {"model_arrays_locked", BeginModelArrays, DrawModelArraysLocked, EndModelArrays, LONG_DRAWS - LONG_DRAWS % 3, 1089},
    {"model_arrays_written", BeginModelWritten, DrawModelWritten, EndModelArrays, LONG_DRAWS, 1089},
    {"model_stream_buffer", BeginModelStream, DrawModelStream, EndModelStream, LONG_DRAWS, 1089},
};

// --- Measuring

struct Measurement {
    uint64_t cycles;
    uint64_t waitCycles;
    uint64_t words;
};

void BeginFrame()
{
    glViewport(0, 0, WIDTH, HEIGHT);
    glClearColor(0.1f, 0.1f, 0.15f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

// One frame of the pattern's draws: the processor's cycles (less the waits for the GPU), the waits, the words.
Measurement MeasureFrame(const Pattern &pattern)
{
    BeginFrame();
    glFinish();
    gpu::PushBufferStatistics before = gpu::GetPushBufferStatistics();
    uint64_t start = TimeStamp();
    for (int draw = 0; draw < pattern.draws; draw++)
        pattern.draw(draw);
    uint64_t cycles = TimeStamp() - start;
    gpu::PushBufferStatistics after = gpu::GetPushBufferStatistics();
    uint64_t waits = after.waitCycles - before.waitCycles;
    glFinish();
    gl::SwapBuffers();
    return Measurement{cycles - std::min(cycles, waits), waits, after.words - before.words};
}

void MeasurePattern(const Pattern &pattern, double cyclesPerMicrosecond)
{
    status::SetDetail("%s", pattern.name);
    while (glGetError() != GL_NO_ERROR) {
        // Clears errors left behind.
    }
    pattern.begin();
    // A frame first, so that programs, textures and caches are warm.
    MeasureFrame(pattern);
    Measurement best = MeasureFrame(pattern);
    for (int frame = 1; frame < FRAMES; frame++) {
        Measurement measured = MeasureFrame(pattern);
        if (measured.cycles < best.cycles)
            best = measured;
    }
    pattern.end();
    GLenum error = glGetError();
    auto draws = static_cast<double>(pattern.draws);
    double cycles = static_cast<double>(best.cycles) / draws;
    double bytes = static_cast<double>(best.words) * 4.0 / draws;
    double waitMicroseconds = static_cast<double>(best.waitCycles) / draws / cyclesPerMicrosecond;
    status::Report(status::Verdict::INFO, "gl_draw_cost: RESULT %s %.0f %.2f %.0f %.2f\n", pattern.name, cycles, cycles / cyclesPerMicrosecond, bytes,
                   waitMicroseconds);
    std::printf("gl_draw_cost: %-22s %8.0f cycles %8.2f us a draw (%.1f cycles an element), %6.0f bytes a draw, waited %.2f us a draw\n", pattern.name,
                cycles, cycles / cyclesPerMicrosecond, cycles / pattern.elements, bytes, waitMicroseconds);
    char detail[48];
    std::snprintf(detail, sizeof(detail), "error 0x%04X", error);
    char check[80];
    std::snprintf(check, sizeof(check), "%s draws without an error", pattern.name);
    Report(error == GL_NO_ERROR, check, detail);
}

// --- The GPU's side of streamed vertices

// Whether the GPU fetches vertices from a stream buffer as fast as from a static buffer object: the model expanded to
// 6 144 vertices without indices (positions and normals padded to 16 bytes, texture coordinates packed: 245 KB), drawn
// GPU_DRAWS times a frame from one source, with little to do on the CPU a draw, so the GPU's time (a timer query around
// the draws) is its own. Sources: a static buffer object written once; a stream buffer written each frame through an
// unsynchronized glMapBufferRange (invalidated at the frame's first write); and one orphaned each frame
// (glBufferData with no data, then glMapBuffer). The fastest of GPU_FRAMES frames counts. xemu writes no GPU times.
constexpr int GPU_DRAWS = 50;
constexpr int GPU_FRAMES = 6;

enum class VertexSource : uint8_t {
    STATIC_BUFFER,
    MAPPED_RANGE,
    ORPHANED,
};

struct ExpandedModel {
    std::vector<float> positions;
    std::vector<float> normals;
    std::vector<float> textureCoordinates;
    size_t positionBytes = 0;
    size_t normalBytes = 0;
    size_t coordinateBytes = 0;
};

ExpandedModel ExpandModel()
{
    ExpandedModel model;
    for (uint16_t index : gridIndices) {
        const Vertex &vertex = gridVertices[index];
        model.positions.insert(model.positions.end(), {vertex.position[0], vertex.position[1], vertex.position[2], 1.0f});
        model.normals.insert(model.normals.end(), {vertex.normal[0], vertex.normal[1], vertex.normal[2], 0.0f});
        model.textureCoordinates.insert(model.textureCoordinates.end(), {vertex.textureCoordinates[0], vertex.textureCoordinates[1]});
    }
    model.positionBytes = model.positions.size() * sizeof(float);
    model.normalBytes = model.normals.size() * sizeof(float);
    model.coordinateBytes = model.textureCoordinates.size() * sizeof(float);
    return model;
}

void WriteModel(const ExpandedModel &model, uint8_t *to)
{
    std::memcpy(to, model.positions.data(), model.positionBytes);
    std::memcpy(to + model.positionBytes, model.normals.data(), model.normalBytes);
    std::memcpy(to + model.positionBytes + model.normalBytes, model.textureCoordinates.data(), model.coordinateBytes);
}

// One frame from source: the GPU's microseconds for the draws and the CPU's for writing and issuing them.
std::pair<double, double> MeasureSourceFrame(VertexSource source, GLuint buffer, const ExpandedModel &model, GLuint query, double cyclesPerMicrosecond)
{
    auto total = static_cast<GLsizeiptr>(model.positionBytes + model.normalBytes + model.coordinateBytes);
    BeginFrame();
    glFinish();
    uint64_t start = TimeStamp();
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    if (source == VertexSource::MAPPED_RANGE) {
        void *to = glMapBufferRange(GL_ARRAY_BUFFER, 0, total, GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT);
        if (to != nullptr)
            WriteModel(model, static_cast<uint8_t *>(to));
        glUnmapBuffer(GL_ARRAY_BUFFER);
    } else if (source == VertexSource::ORPHANED) {
        glBufferData(GL_ARRAY_BUFFER, total, nullptr, GL_STREAM_DRAW);
        void *to = glMapBuffer(GL_ARRAY_BUFFER, GL_WRITE_ONLY);
        if (to != nullptr)
            WriteModel(model, static_cast<uint8_t *>(to));
        glUnmapBuffer(GL_ARRAY_BUFFER);
    }
    glVertexPointer(3, GL_FLOAT, 16, nullptr);
    glNormalPointer(GL_FLOAT, 16, reinterpret_cast<const void *>(model.positionBytes));
    glTexCoordPointer(2, GL_FLOAT, 0, reinterpret_cast<const void *>(model.positionBytes + model.normalBytes));
    glBeginQuery(GL_TIME_ELAPSED, query);
    for (int draw = 0; draw < GPU_DRAWS; draw++) {
        LoadCellMatrix(draw);
        glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(gridIndices.size()));
    }
    glEndQuery(GL_TIME_ELAPSED);
    double cpu = static_cast<double>(TimeStamp() - start) / cyclesPerMicrosecond;
    glFinish();
    GLuint64 nanoseconds = 0;
    glGetQueryObjectui64v(query, GL_QUERY_RESULT, &nanoseconds);
    gl::SwapBuffers();
    return {static_cast<double>(nanoseconds) / 1000.0, cpu};
}

void MeasureVertexSources(double cyclesPerMicrosecond)
{
    status::SetDetail("vertex sources");
    ExpandedModel model = ExpandModel();
    auto total = static_cast<GLsizeiptr>(model.positionBytes + model.normalBytes + model.coordinateBytes);
    std::vector<uint8_t> packed(static_cast<size_t>(total));
    WriteModel(model, packed.data());
    GLuint buffers[3] = {};
    glGenBuffers(3, buffers);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glBufferData(GL_ARRAY_BUFFER, total, packed.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[1]);
    glBufferData(GL_ARRAY_BUFFER, total, nullptr, GL_STREAM_DRAW);
    GLuint query = 0;
    glGenQueries(1, &query);
    BeginFixedFunction();
    glDisableClientState(GL_COLOR_ARRAY);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_NORMAL_ARRAY);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    const struct {
        const char *name;
        VertexSource source;
        GLuint buffer;
    } sources[] = {{"static_buffer", VertexSource::STATIC_BUFFER, buffers[0]},
                   {"mapped_range", VertexSource::MAPPED_RANGE, buffers[1]},
                   {"orphaned", VertexSource::ORPHANED, buffers[2]}};
    double gpuOf[3] = {};
    for (size_t index = 0; index < std::size(sources); index++) {
        double bestGpu = 0.0;
        double bestCpu = 0.0;
        for (int frame = 0; frame <= GPU_FRAMES; frame++) {
            auto [gpu, cpu] = MeasureSourceFrame(sources[index].source, sources[index].buffer, model, query, cyclesPerMicrosecond);
            // The first frame warms the buffers up.
            if (frame > 0 && (bestGpu == 0.0 || gpu < bestGpu)) {
                bestGpu = gpu;
                bestCpu = cpu;
            }
        }
        gpuOf[index] = bestGpu;
        status::Report(status::Verdict::INFO, "gl_draw_cost: RESULT gpu_%s %.2f %.2f\n", sources[index].name, bestGpu / GPU_DRAWS, bestCpu / GPU_DRAWS);
        std::printf("gl_draw_cost: %-22s GPU %8.2f us a draw, CPU %8.2f us a draw (6 144 vertices, 245 KB)\n", sources[index].name,
                    bestGpu / GPU_DRAWS, bestCpu / GPU_DRAWS);
    }
    EndFixedFunction();
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glDeleteBuffers(3, buffers);
    glDeleteQueries(1, &query);
    if (gpuOf[0] == 0.0) {
        status::Report(status::Verdict::DEVIATION, "gl_draw_cost: DEVIATION vertex sources: no GPU times (xemu writes none)\n");
        return;
    }
    char detail[96];
    std::snprintf(detail, sizeof(detail), "static %.1f, mapped range %.1f, orphaned %.1f us a draw", gpuOf[0] / GPU_DRAWS, gpuOf[1] / GPU_DRAWS,
                  gpuOf[2] / GPU_DRAWS);
    Report(gpuOf[1] <= gpuOf[0] * 1.05 && gpuOf[2] <= gpuOf[0] * 1.05, "the GPU reads streamed vertices as fast as a static buffer's", detail);
}

// --- The draws' waits for staging room, and the slow-frame line

// A context with the smallest staging ring draws client arrays far larger than it: its draws wait for the GPU, and
// GetStagingStatistics counts the waits; draws from a buffer object stage nothing and wait for none. One context exists at
// a time: this runs before the patterns' context is made.
// Whether the GPU writes time stamps into its reports: a console's does, xemu's stay 0.
bool GpuWritesTimeStamps()
{
    GLuint query = 0;
    glGenQueries(1, &query);
    glQueryCounter(query, GL_TIMESTAMP);
    glFinish();
    GLuint64 stamp = 0;
    glGetQueryObjectui64v(query, GL_QUERY_RESULT, &stamp);
    glDeleteQueries(1, &query);
    return stamp != 0;
}

void CheckStagingWaits()
{
    gl::ContextAttributes attributes;
    attributes.stagingBytes = 64 * 1024;
    gl::Context *small = gl::CreateContext(attributes);
    if (small == nullptr || !gl::MakeCurrent(small)) {
        Report(false, "a context with a 64 KB staging ring");
        return;
    }
    // Each draw covers the whole screen, blended, so the GPU falls far behind the copies (a console's GPU keeps up with
    // small ones) and the ring's head comes back to segments it still reads.
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(-0.5, 0.5, -0.5, 0.5, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(3, GL_FLOAT, sizeof(Vertex), gridVertices.front().position);
    glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(Vertex), gridVertices.front().color);
    for (int draw = 0; draw < 200; draw++) {
        glDrawRangeElements(GL_TRIANGLES, 0, static_cast<GLuint>(gridVertices.size() - 1), static_cast<GLsizei>(gridIndices.size()), GL_UNSIGNED_SHORT,
                            gridIndices.data());
    }
    glFinish();
    gl::StagingStatistics staged = gl::GetStagingStatistics();
    GLuint buffer = MakeBuffer(GL_ARRAY_BUFFER, gridVertices.data(), gridVertices.size() * sizeof(Vertex));
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glVertexPointer(3, GL_FLOAT, sizeof(Vertex), reinterpret_cast<const void *>(offsetof(Vertex, position)));
    glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(Vertex), reinterpret_cast<const void *>(offsetof(Vertex, color)));
    for (int draw = 0; draw < 200; draw++) {
        glDrawRangeElements(GL_TRIANGLES, 0, static_cast<GLuint>(gridVertices.size() - 1), static_cast<GLsizei>(gridIndices.size()), GL_UNSIGNED_SHORT,
                            gridIndices.data());
    }
    glFinish();
    gl::StagingStatistics after = gl::GetStagingStatistics();
    glDeleteBuffers(1, &buffer);
    char detail[96];
    std::snprintf(detail, sizeof(detail), "%llu waits, %.2f ms", static_cast<unsigned long long>(staged.waits),
                  static_cast<double>(staged.waitCycles) / 733333.0);
    // xemu's GPU takes the draws as fast as its own thread runs: some runs wait and some never do.
    if (staged.waits == 0 && !GpuWritesTimeStamps())
        status::Report(status::Verdict::DEVIATION, "gl_draw_cost: DEVIATION staging waits: none (xemu's GPU kept up with the draws)\n");
    else
        Report(staged.waits > 0, "200 full-screen client-array draws of 39 KB through a 64 KB ring wait for staging room", detail);
    std::snprintf(detail, sizeof(detail), "%llu waits more", static_cast<unsigned long long>(after.waits - staged.waits));
    Report(after.waits == staged.waits, "draws from a buffer object wait for no staging room", detail);
    gl::DestroyContext(small);
}

// A frame made slower than the statistics' slow-frame time gets a line of its own (and, where the GPU writes time
// stamps, a line of its GPU time); the frames around it do not.
void CheckSlowFrameLine()
{
    // The lines go into memory, read back once the frames are done.
    static char text[16384];
    std::FILE *file = fmemopen(text, sizeof(text), "w+");
    if (file == nullptr) {
        Report(false, "the slow-frame lines' memory file opens");
        return;
    }
    gl::FrameStatisticsSettings settings;
    settings.reportSeconds = 0.5f;
    settings.file = file;
    settings.name = "gl_draw_cost frames";
    settings.slowFrameMilliseconds = 40.0f;
    gl::FrameStatistics *statistics = gl::CreateFrameStatistics(settings);
    for (int frame = 0; frame < 60; frame++) {
        gl::BeginFrame(statistics);
        gl::BeginPass(statistics, "clear");
        BeginFrame();
        gl::EndPass(statistics);
        if (frame == 20) {
            Clock::time_point start = Clock::now();
            while (Clock::now() - start < std::chrono::milliseconds(60)) {
                // The slow frame's work.
            }
        }
        gl::EndFrame(statistics);
        gl::SwapBuffers();
    }
    bool gpuMeasured = gl::GetLastFrameReport(statistics).gpuFrames > 0;
    gl::DestroyFrameStatistics(statistics);
    std::fflush(file);
    std::rewind(file);
    char line[512];
    int slowLines = 0;
    int gpuLines = 0;
    while (std::fgets(line, sizeof(line), file) != nullptr) {
        if (std::strstr(line, ": slow frame ") != nullptr)
            slowLines++;
        if (std::strstr(line, ": the slow frame of ") != nullptr && std::strstr(line, "clear ") != nullptr)
            gpuLines++;
    }
    std::fclose(file);
    char detail[64];
    std::snprintf(detail, sizeof(detail), "%d slow-frame lines, %d with GPU times", slowLines, gpuLines);
    Report(slowLines == 1, "one frame over the slow-frame time gets one line", detail);
    Report(!gpuMeasured || gpuLines == 1, "its GPU time and passes follow once read (where the GPU writes time stamps)", detail);
}

}  // namespace

int main()
{
    if (!video::SetMode(WIDTH, HEIGHT, 32, video::DEFAULT_REFRESH_HZ))
        return 1;
    MakeMatrices();
    BuildCube();
    BuildGrid();
    CheckStagingWaits();
    gl::ContextResult result = gl::ContextResult::SUCCESS;
    gl::Context *context = gl::CreateContext(gl::ContextAttributes{}, &result);
    if (context == nullptr || !gl::MakeCurrent(context)) {
        std::printf("gl_draw_cost: no context: %s\n", gl::DescribeContextResult(result));
        return 1;
    }
    if (!gl::SetSwapInterval(0))
        std::printf("gl_draw_cost: the swap interval stays as it was\n");
    std::printf("gl_draw_cost: start\n");
    status::Start("gl_draw_cost", 3, status::Display::OVER_GPU);
    status::Begin("objects");
    MakeObjects();
    double cyclesPerMicrosecond = CyclesPerMicrosecond();
    std::printf("gl_draw_cost: the time stamp counter runs at %.1f MHz\n", cyclesPerMicrosecond);
    status::Begin("patterns");
    for (const Pattern &pattern : PATTERNS)
        MeasurePattern(pattern, cyclesPerMicrosecond);
    MeasureVertexSources(cyclesPerMicrosecond);
    status::Begin("slow frames");
    CheckSlowFrameLine();
    std::printf("gl_draw_cost: done, %d passed, %d failed\n", passed, failed);
    status::Finish();
    for (;;) {
        const Pattern &pattern = PATTERNS[9];
        BeginFrame();
        pattern.begin();
        for (int draw = 0; draw < pattern.draws; draw++)
            pattern.draw(draw);
        pattern.end();
        status::DrawOverFrame();
        gl::SwapBuffers();
    }
}
