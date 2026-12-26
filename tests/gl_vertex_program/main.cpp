// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The OpenGL vertex program tests (the extension specifications' example programs render correctly, fixed function and
// an equivalent vertex program give the same image), through SDL_GL_*: ARB_vertex_program and NV_vertex_program(1.1)
// program objects, loading and its errors, the limits, state bindings (matrices, lights, materials), environment, local
// and program parameters, NV tracked matrices, program matrices, relative addressing, the instructions the assembler
// builds from others, generic attributes and their aliasing with the conventional ones (arrays, immediate mode, current
// values), position invariance against a fixed-function depth pass, switching between fixed function and programs,
// display lists and glProgramMicrocodeXODK. Each scene is drawn into the back buffer and read back.
//
// One line per check goes to the debug output, so a console run's serial log is the result:
//     gl_vertex_program: PASS|FAIL <group>: <check> (<what was read>)
// "gl_vertex_program: running <group>" comes before each group, so a GPU halt names it; "gl_vertex_program: done, P
// passed, F failed, D deviations" ends the run; a check xemu is known to get wrong (it lacks two-sided colours) prints
// DEVIATION instead of FAIL there, and must PASS on a console. The title then keeps drawing a lit, turning quad through a
// program for a screenshot.
// While the checks run the display shows the status screen (tests/common/test_status.hpp) in place of the GPU's frames;
// the frames drawn afterwards carry the status's name, counts and verdict at the top.

#include <GL/gl.h>
#include <GL/glext.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <xodk.hpp>
#include <xodk/graphics/gl.h>
#include <xodk/graphics/shader.hpp>
#include <string>
#include <vector>

#include "test_status.hpp"

namespace status = tests::status;
using namespace xodk::graphics;

namespace {

constexpr int WIDTH = 640;
constexpr int HEIGHT = 480;

int passed = 0;
int failed = 0;
int deviations = 0;
const char *currentGroup = "";

void BeginGroup(const char *group)
{
    currentGroup = group;
    std::printf("gl_vertex_program: running %s\n", group);
    status::Begin("%s", group);
}

void Report(bool ok, const char *check, const char *detail = "")
{
    if (ok)
        passed++;
    else
        failed++;
    status::Report(ok ? status::Verdict::PASS : status::Verdict::FAIL, "gl_vertex_program: %s %s: %s (%s)\n", ok ? "PASS" : "FAIL", currentGroup, check,
                   detail);
}

// A check xemu gets wrong (gap names what it lacks): a failure there is a deviation; on a console it must pass.
void ReportXemuGap(bool ok, const char *check, const char *detail, const char *gap)
{
    if (ok) {
        passed++;
        status::Report(status::Verdict::PASS, "gl_vertex_program: PASS %s: %s (%s)\n", currentGroup, check, detail);
        return;
    }
    deviations++;
    status::Report(status::Verdict::DEVIATION, "gl_vertex_program: DEVIATION %s: %s (%s; xemu %s)\n", currentGroup, check, detail, gap);
}

// --- Reading pixels back

struct Pixel {
    int red;
    int green;
    int blue;
};

uint32_t RawPixelAt(int x, int y)
{
    const auto *pixels = reinterpret_cast<const volatile uint32_t *>(gpu::GetBackBuffer());
    uint32_t pitch = gpu::GetFramebufferPitch() / sizeof(uint32_t);
    return pixels[static_cast<uint32_t>(HEIGHT - 1 - y) * pitch + static_cast<uint32_t>(x)] & 0x00FFFFFF;
}

// The back buffer's pixel at GL window coordinates (origin bottom left), once the GPU has drawn everything.
Pixel PixelAt(int x, int y)
{
    uint32_t value = RawPixelAt(x, y);
    return Pixel{static_cast<int>((value >> 16) & 0xFF), static_cast<int>((value >> 8) & 0xFF), static_cast<int>(value & 0xFF)};
}

void CheckPixel(const char *check, int x, int y, int red, int green, int blue, int tolerance = 4)
{
    Pixel pixel = PixelAt(x, y);
    bool ok = std::abs(pixel.red - red) <= tolerance && std::abs(pixel.green - green) <= tolerance && std::abs(pixel.blue - blue) <= tolerance;
    char detail[112];
    std::snprintf(detail, sizeof(detail), "(%d, %d) is %d %d %d, expected %d %d %d", x, y, pixel.red, pixel.green, pixel.blue, red, green, blue);
    Report(ok, check, detail);
}

// The region compared for "the same image": the middle of the screen.
constexpr int REGION_X = 160;
constexpr int REGION_Y = 120;
constexpr int REGION_WIDTH = 320;
constexpr int REGION_HEIGHT = 240;

std::vector<uint32_t> CaptureRegion()
{
    std::vector<uint32_t> region;
    region.reserve(REGION_WIDTH * REGION_HEIGHT);
    for (int y = REGION_Y; y < REGION_Y + REGION_HEIGHT; y++) {
        for (int x = REGION_X; x < REGION_X + REGION_WIDTH; x++)
            region.push_back(RawPixelAt(x, y));
    }
    return region;
}

// Compares the region with reference: pixels whose channels differ by more than 2, which must be few (edge pixels the
// two transforms' rounding may decide differently) and none inside; lit is how many pixels are not the clear colour.
void CompareRegion(const char *check, const std::vector<uint32_t> &reference, int allowed)
{
    std::vector<uint32_t> region = CaptureRegion();
    int different = 0;
    int lit = 0;
    for (size_t index = 0; index < region.size(); index++) {
        uint32_t a = region[index];
        uint32_t b = reference[index];
        if (b != 0)
            lit++;
        for (int shift = 0; shift < 24; shift += 8) {
            int difference = std::abs(static_cast<int>((a >> shift) & 0xFF) - static_cast<int>((b >> shift) & 0xFF));
            if (difference > 2) {
                different++;
                break;
            }
        }
    }
    char detail[112];
    std::snprintf(detail, sizeof(detail), "%d of %d drawn pixels differ, at most %d may", different, lit, allowed);
    Report(lit > 1000 && different <= allowed, check, detail);
}

// --- Drawing

void ClearToBlack()
{
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClearDepth(1.0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

// A perspective view of a turned quad (or a quad straight on, for flat colour checks), with its normals and colours.
void UseTurnedView()
{
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-1.0, 1.0, -0.75, 0.75, 1.0, 10.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glTranslatef(0.0f, 0.0f, -3.0f);
    glRotatef(35.0f, 1.0f, 1.0f, 0.0f);
    glRotatef(20.0f, 0.0f, 0.0f, 1.0f);
}

void UseFlatView()
{
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(-1.0, 1.0, -1.0, 1.0, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
}

constexpr GLfloat QUAD_POSITIONS[] = {-0.8f, -0.8f, 0.0f, 0.8f, -0.8f, 0.0f, 0.8f, 0.8f, 0.0f, -0.8f, 0.8f, 0.0f};
constexpr GLfloat QUAD_COLORS[] = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f, 1.0f};
constexpr GLfloat QUAD_NORMALS[] = {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f};

// The quad from client arrays (positions, colours, normals).
void DrawQuadArrays()
{
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glEnableClientState(GL_NORMAL_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, QUAD_POSITIONS);
    glColorPointer(4, GL_FLOAT, 0, QUAD_COLORS);
    glNormalPointer(GL_FLOAT, 0, QUAD_NORMALS);
    glDrawArrays(GL_QUADS, 0, 4);
    glDisableClientState(GL_VERTEX_ARRAY);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_NORMAL_ARRAY);
}

// Loads text into program object name (bound to GL_VERTEX_PROGRAM_ARB); false, with the error printed, when it fails.
bool LoadArb(GLuint name, const char *text)
{
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, name);
    glProgramStringARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_FORMAT_ASCII_ARB, static_cast<GLsizei>(std::strlen(text)), text);
    if (glGetError() == GL_NO_ERROR)
        return true;
    GLint position = 0;
    glGetIntegerv(GL_PROGRAM_ERROR_POSITION_ARB, &position);
    std::printf("gl_vertex_program: (program %u did not load at %d: %s)\n", name, position,
                reinterpret_cast<const char *>(glGetString(GL_PROGRAM_ERROR_STRING_ARB)));
    return false;
}

// --- Programs

// The position by the MVP matrix and the vertex colour.
constexpr const char *TRANSFORM_PROGRAM = "!!ARBvp1.0\n"
                                          "# T3.3: the fixed-function transform and colour.\n"
                                          "PARAM mvp[4] = { state.matrix.mvp };\n"
                                          "DP4 result.position.x, mvp[0], vertex.position;\n"
                                          "DP4 result.position.y, mvp[1], vertex.position;\n"
                                          "DP4 result.position.z, mvp[2], vertex.position;\n"
                                          "DP4 result.position.w, mvp[3], vertex.position;\n"
                                          "MOV result.color, vertex.color;\n"
                                          "END\n";

// The ARB_vertex_program specification's lighting example: a directional light's ambient, diffuse and specular terms
// through LIT, with the half-angle vector.
constexpr const char *LIGHTING_PROGRAM = "!!ARBvp1.0\n"
                                         "ATTRIB iPos = vertex.position;\n"
                                         "ATTRIB iNormal = vertex.normal;\n"
                                         "PARAM mvinv[4] = { state.matrix.modelview.invtrans };\n"
                                         "PARAM mvp[4] = { state.matrix.mvp };\n"
                                         "PARAM lightDir = state.light[0].position;\n"
                                         "PARAM halfDir = state.light[0].half;\n"
                                         "PARAM specExp = state.material.shininess;\n"
                                         "PARAM ambientCol = state.lightprod[0].ambient;\n"
                                         "PARAM diffuseCol = state.lightprod[0].diffuse;\n"
                                         "PARAM specularCol = state.lightprod[0].specular;\n"
                                         "TEMP xfNormal, temp, dots;\n"
                                         "OUTPUT oPos = result.position;\n"
                                         "OUTPUT oColor = result.color;\n"
                                         "DP4 oPos.x, mvp[0], iPos;\n"
                                         "DP4 oPos.y, mvp[1], iPos;\n"
                                         "DP4 oPos.z, mvp[2], iPos;\n"
                                         "DP4 oPos.w, mvp[3], iPos;\n"
                                         "DP3 xfNormal.x, mvinv[0], iNormal;\n"
                                         "DP3 xfNormal.y, mvinv[1], iNormal;\n"
                                         "DP3 xfNormal.z, mvinv[2], iNormal;\n"
                                         "DP3 dots.x, xfNormal, lightDir;\n"
                                         "DP3 dots.y, xfNormal, halfDir;\n"
                                         "MOV dots.w, specExp.x;\n"
                                         "LIT dots, dots;\n"
                                         "MAD temp, dots.y, diffuseCol, ambientCol;\n"
                                         "MAD oColor.xyz, dots.z, specularCol, temp;\n"
                                         "MOV oColor.w, diffuseCol.w;\n"
                                         "END\n";

// NV_vertex_program's form of the transform: the tracked MVP matrix in c[0]-c[3].
constexpr const char *NV_TRANSFORM_PROGRAM = "!!VP1.0\n"
                                             "DP4 o[HPOS].x, c[0], v[OPOS];\n"
                                             "DP4 o[HPOS].y, c[1], v[OPOS];\n"
                                             "DP4 o[HPOS].z, c[2], v[OPOS];\n"
                                             "DP4 o[HPOS].w, c[3], v[OPOS];\n"
                                             "MOV o[COL0], v[COL0];\n"
                                             "END\n";

// The position as it is (a flat view: x and y on the screen from -1 to 1) and the colour from a parameter or attribute.
std::string FlatProgram(const char *color)
{
    return std::string("!!ARBvp1.0\nMOV result.position, vertex.position;\n") + color + "END\n";
}

// --- Queries and loading

void TestQueries()
{
    BeginGroup("queries");
    const char *extensions = reinterpret_cast<const char *>(glGetString(GL_EXTENSIONS));
    bool listed = extensions != nullptr && std::strstr(extensions, "GL_ARB_vertex_program") != nullptr
                  && std::strstr(extensions, "GL_NV_vertex_program ") != nullptr
                  && std::strstr(extensions, "GL_NV_vertex_program1_1") != nullptr;
    Report(listed, "the extensions are listed");
    GLint attributes = 0;
    GLint matrices = 0;
    glGetIntegerv(GL_MAX_VERTEX_ATTRIBS_ARB, &attributes);
    glGetIntegerv(GL_MAX_PROGRAM_MATRICES_ARB, &matrices);
    char detail[96];
    std::snprintf(detail, sizeof(detail), "%d attributes, %d program matrices", attributes, matrices);
    Report(attributes == 16 && matrices == 8, "GL_MAX_VERTEX_ATTRIBS_ARB, GL_MAX_PROGRAM_MATRICES_ARB", detail);
    GLint instructions = 0;
    GLint native = 0;
    GLint temporaries = 0;
    GLint parameters = 0;
    GLint environment = 0;
    GLint local = 0;
    glGetProgramivARB(GL_VERTEX_PROGRAM_ARB, GL_MAX_PROGRAM_INSTRUCTIONS_ARB, &instructions);
    glGetProgramivARB(GL_VERTEX_PROGRAM_ARB, GL_MAX_PROGRAM_NATIVE_INSTRUCTIONS_ARB, &native);
    glGetProgramivARB(GL_VERTEX_PROGRAM_ARB, GL_MAX_PROGRAM_TEMPORARIES_ARB, &temporaries);
    glGetProgramivARB(GL_VERTEX_PROGRAM_ARB, GL_MAX_PROGRAM_PARAMETERS_ARB, &parameters);
    glGetProgramivARB(GL_VERTEX_PROGRAM_ARB, GL_MAX_PROGRAM_ENV_PARAMETERS_ARB, &environment);
    glGetProgramivARB(GL_VERTEX_PROGRAM_ARB, GL_MAX_PROGRAM_LOCAL_PARAMETERS_ARB, &local);
    std::snprintf(detail, sizeof(detail), "%d (%d native) instructions, %d temporaries, %d/%d/%d parameters", instructions, native, temporaries, parameters,
                  environment, local);
    Report(instructions == 128 && native == 134 && temporaries == 12 && parameters == 96 && environment == 96 && local == 96, "the program limits", detail);
    Report(glGetError() == GL_NO_ERROR, "no error from the queries");
}

void TestLoading()
{
    BeginGroup("loading");
    GLuint names[3] = {};
    glGenProgramsARB(3, names);
    Report(names[0] != 0 && names[1] != names[0] && glIsProgramARB(names[0]) == GL_FALSE, "glGenProgramsARB names, not objects until bound");
    bool loaded = LoadArb(names[0], TRANSFORM_PROGRAM);
    GLint position = 0;
    glGetIntegerv(GL_PROGRAM_ERROR_POSITION_ARB, &position);
    Report(loaded && position == -1 && glIsProgramARB(names[0]) == GL_TRUE, "a valid program loads, error position -1");
    GLint count = 0;
    GLint nativeCount = 0;
    GLint length = 0;
    GLint parameterCount = 0;
    glGetProgramivARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_INSTRUCTIONS_ARB, &count);
    glGetProgramivARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_NATIVE_INSTRUCTIONS_ARB, &nativeCount);
    glGetProgramivARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_LENGTH_ARB, &length);
    glGetProgramivARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_PARAMETERS_ARB, &parameterCount);
    char detail[112];
    std::snprintf(detail, sizeof(detail), "%d instructions, %d slots, length %d, %d parameters", count, nativeCount, length, parameterCount);
    Report(count == 5 && nativeCount >= 5 && nativeCount <= 7 && length == static_cast<GLint>(std::strlen(TRANSFORM_PROGRAM)) && parameterCount == 4,
           "glGetProgramivARB of the loaded program", detail);
    std::vector<char> text(static_cast<size_t>(length) + 1, '\0');
    glGetProgramStringARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_STRING_ARB, text.data());
    Report(std::strcmp(text.data(), TRANSFORM_PROGRAM) == 0, "glGetProgramStringARB gives the text back");

    // An error: the position is the byte offset of the bad token, the program keeps its last valid text.
    const char *bad = "!!ARBvp1.0\nMOV result.position, vertex.position;\nMOV result.color, nowhere;\nEND\n";
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, names[1]);
    glProgramStringARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_FORMAT_ASCII_ARB, static_cast<GLsizei>(std::strlen(bad)), bad);
    GLenum error = glGetError();
    glGetIntegerv(GL_PROGRAM_ERROR_POSITION_ARB, &position);
    const char *message = reinterpret_cast<const char *>(glGetString(GL_PROGRAM_ERROR_STRING_ARB));
    GLint expected = static_cast<GLint>(std::strstr(bad, "nowhere") - bad);
    std::snprintf(detail, sizeof(detail), "error 0x%04X at %d (expected %d): %s", error, position, expected, message != nullptr ? message : "");
    Report(error == GL_INVALID_OPERATION && position == expected && message != nullptr && std::strstr(message, "nowhere") != nullptr,
           "a bad program: GL_INVALID_OPERATION, its position and message", detail);

    // Drawing with vertex programs on and the bound program not loaded is an error, and draws nothing.
    glEnable(GL_VERTEX_PROGRAM_ARB);
    ClearToBlack();
    UseFlatView();
    DrawQuadArrays();
    error = glGetError();
    glFinish();
    Pixel pixel = PixelAt(WIDTH / 2, HEIGHT / 2);
    std::snprintf(detail, sizeof(detail), "error 0x%04X, centre %d %d %d", error, pixel.red, pixel.green, pixel.blue);
    Report(error == GL_INVALID_OPERATION && pixel.red == 0 && pixel.green == 0 && pixel.blue == 0, "a draw without a loaded program", detail);
    glDisable(GL_VERTEX_PROGRAM_ARB);

    // The same text into a second object (the microcode cache gives the same program).
    Report(LoadArb(names[2], TRANSFORM_PROGRAM), "the same text loads into another object");
    glGetProgramivARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_NATIVE_INSTRUCTIONS_ARB, &count);
    Report(count == nativeCount, "the second object's program is the first's", "");
    glDeleteProgramsARB(3, names);
    GLint binding = -1;
    glGetIntegerv(GL_VERTEX_PROGRAM_BINDING_NV, &binding);
    Report(glIsProgramARB(names[0]) == GL_FALSE && binding == 0 && glGetError() == GL_NO_ERROR, "deleting the bound program binds 0");
}

// --- Fixed function and the same transform in a program

void TestTransform()
{
    BeginGroup("transform");
    GLuint program = 0;
    glGenProgramsARB(1, &program);
    if (!LoadArb(program, TRANSFORM_PROGRAM)) {
        Report(false, "the transform program loads");
        return;
    }
    glEnable(GL_DEPTH_TEST);
    UseTurnedView();
    ClearToBlack();
    DrawQuadArrays();
    glFinish();
    std::vector<uint32_t> reference = CaptureRegion();

    glEnable(GL_VERTEX_PROGRAM_ARB);
    ClearToBlack();
    DrawQuadArrays();
    glFinish();
    CompareRegion("ARB program = fixed function (turned, coloured quad)", reference, 64);

    // NV_vertex_program with the tracked MVP matrix.
    GLuint nvProgram = 0;
    glGenProgramsNV(1, &nvProgram);
    glLoadProgramNV(GL_VERTEX_PROGRAM_NV, nvProgram, static_cast<GLsizei>(std::strlen(NV_TRANSFORM_PROGRAM)),
                    reinterpret_cast<const GLubyte *>(NV_TRANSFORM_PROGRAM));
    glBindProgramNV(GL_VERTEX_PROGRAM_NV, nvProgram);
    glTrackMatrixNV(GL_VERTEX_PROGRAM_NV, 0, GL_MODELVIEW_PROJECTION_NV, GL_IDENTITY_NV);
    Report(glGetError() == GL_NO_ERROR, "NV program loads and tracks GL_MODELVIEW_PROJECTION_NV");
    ClearToBlack();
    DrawQuadArrays();
    glFinish();
    CompareRegion("NV program with a tracked matrix = fixed function", reference, 64);
    GLfloat tracked[4] = {};
    glGetProgramParameterfvNV(GL_VERTEX_PROGRAM_NV, 3, GL_PROGRAM_PARAMETER_NV, tracked);
    GLfloat projection[16];
    GLfloat modelView[16];
    glGetFloatv(GL_PROJECTION_MATRIX, projection);
    glGetFloatv(GL_MODELVIEW_MATRIX, modelView);
    // Row 3 of projection x model-view (the frustum's row 3 is (0, 0, -1, 0)).
    float expected = -modelView[2 * 4 + 2];
    char detail[96];
    std::snprintf(detail, sizeof(detail), "c[3].z %g, expected %g", tracked[2], expected);
    Report(std::fabs(tracked[2] - expected) < 1e-4f && std::fabs(projection[11] + 1.0f) < 1e-6f, "the tracked rows are readable", detail);
    glTrackMatrixNV(GL_VERTEX_PROGRAM_NV, 0, GL_NONE, GL_IDENTITY_NV);

    // Fixed function again after programs.
    glDisable(GL_VERTEX_PROGRAM_ARB);
    ClearToBlack();
    DrawQuadArrays();
    glFinish();
    CompareRegion("fixed function again after programs", reference, 0);
    glDeleteProgramsARB(1, &program);
    glDeleteProgramsNV(1, &nvProgram);
    glDisable(GL_DEPTH_TEST);
}

// --- Clip planes under a program

// The NV2A clips through texture stages that read the coordinates a program writes: XODK's GL adds the distances to the
// planes to the program, so an ARB program's draw is clipped as the fixed-function one is.
void TestClipPlanes()
{
    BeginGroup("clip planes");
    GLuint program = 0;
    glGenProgramsARB(1, &program);
    if (!LoadArb(program, TRANSFORM_PROGRAM)) {
        Report(false, "the transform program loads");
        return;
    }
    glEnable(GL_DEPTH_TEST);
    UseTurnedView();
    // x >= 0 in eye coordinates: the right half of the screen.
    glPushMatrix();
    glLoadIdentity();
    static const GLdouble RIGHT_HALF[4] = {1.0, 0.0, 0.0, 0.0};
    glClipPlane(GL_CLIP_PLANE0, RIGHT_HALF);
    glPopMatrix();
    glEnable(GL_CLIP_PLANE0);
    ClearToBlack();
    DrawQuadArrays();
    glFinish();
    std::vector<uint32_t> reference = CaptureRegion();

    glEnable(GL_VERTEX_PROGRAM_ARB);
    ClearToBlack();
    DrawQuadArrays();
    glFinish();
    CompareRegion("an ARB program's draw is clipped as fixed function's", reference, 64);
    CheckPixel("left of the plane: clipped", WIDTH / 2 - 40, HEIGHT / 2, 0, 0, 0);
    Pixel kept = PixelAt(WIDTH / 2 + 40, HEIGHT / 2);
    Report(kept.red + kept.green + kept.blue > 60, "right of the plane: drawn");

    glDisable(GL_CLIP_PLANE0);
    ClearToBlack();
    DrawQuadArrays();
    glFinish();
    Pixel unclipped = PixelAt(WIDTH / 2 - 40, HEIGHT / 2);
    Report(unclipped.red + unclipped.green + unclipped.blue > 60, "the plane off: the left is drawn again");
    glDisable(GL_VERTEX_PROGRAM_ARB);
    glDeleteProgramsARB(1, &program);
    glDisable(GL_DEPTH_TEST);

    // A command that fails says so on the debug output ("OpenGL: GL_INVALID_VALUE in glSecondaryColorPointer").
    static const GLfloat COLOURS[4] = {};
    glSecondaryColorPointer(4, GL_FLOAT, 0, COLOURS);
    Report(glGetError() == GL_INVALID_VALUE, "glSecondaryColorPointer takes 3 components only");
}

// --- The specification's lighting example against fixed-function lighting

void SetLight(const GLfloat direction[4], bool specular, GLfloat shininess)
{
    const GLfloat white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    const GLfloat black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    const GLfloat ambient[4] = {0.1f, 0.1f, 0.2f, 1.0f};
    const GLfloat diffuse[4] = {0.8f, 0.5f, 0.3f, 1.0f};
    const GLfloat specularColor[4] = {0.6f, 0.6f, 0.6f, 1.0f};
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();
    glLightfv(GL_LIGHT0, GL_POSITION, direction);
    glPopMatrix();
    glLightfv(GL_LIGHT0, GL_AMBIENT, white);
    glLightfv(GL_LIGHT0, GL_DIFFUSE, white);
    glLightfv(GL_LIGHT0, GL_SPECULAR, white);
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT, black);
    glMaterialfv(GL_FRONT_AND_BACK, GL_AMBIENT, ambient);
    glMaterialfv(GL_FRONT_AND_BACK, GL_DIFFUSE, diffuse);
    glMaterialfv(GL_FRONT_AND_BACK, GL_SPECULAR, specular ? specularColor : black);
    glMaterialfv(GL_FRONT_AND_BACK, GL_EMISSION, black);
    glMaterialf(GL_FRONT_AND_BACK, GL_SHININESS, shininess);
}

void TestLighting()
{
    BeginGroup("lighting");
    GLuint program = 0;
    glGenProgramsARB(1, &program);
    if (!LoadArb(program, LIGHTING_PROGRAM)) {
        Report(false, "the specification's lighting example loads");
        return;
    }
    // Ambient and diffuse (no specular): the program and fixed-function lighting compute the same.
    const GLfloat direction[4] = {0.36f, 0.48f, 0.8f, 0.0f};
    SetLight(direction, false, 10.0f);
    glEnable(GL_LIGHTING);
    glEnable(GL_LIGHT0);
    glEnable(GL_DEPTH_TEST);
    UseTurnedView();
    ClearToBlack();
    DrawQuadArrays();
    glFinish();
    std::vector<uint32_t> reference = CaptureRegion();
    glEnable(GL_VERTEX_PROGRAM_ARB);
    ClearToBlack();
    DrawQuadArrays();
    glFinish();
    CompareRegion("the lighting example = fixed-function lighting (ambient, diffuse)", reference, 64);

    // Straight on with specular: N = (0, 0, 1), L = (0.36, 0.48, 0.8), H = normalize(L + (0, 0, 1)); colour = ambient +
    // diffuse N.L + specular (N.H)^shininess.
    UseFlatView();
    SetLight(direction, true, 8.0f);
    ClearToBlack();
    DrawQuadArrays();
    glFinish();
    float halfLength = std::sqrt(0.36f * 0.36f + 0.48f * 0.48f + 1.8f * 1.8f);
    float specular = 0.6f * std::pow(1.8f / halfLength, 8.0f);
    auto channel = [specular](float ambient, float diffuse) {
        return static_cast<int>(std::lround(std::min(1.0f, ambient + diffuse * 0.8f + specular) * 255.0f));
    };
    CheckPixel("the lighting example with specular, straight on", WIDTH / 2, HEIGHT / 2, channel(0.1f, 0.8f), channel(0.1f, 0.5f), channel(0.2f, 0.3f), 6);
    glDisable(GL_VERTEX_PROGRAM_ARB);
    glDisable(GL_LIGHTING);
    glDisable(GL_DEPTH_TEST);
    glDeleteProgramsARB(1, &program);
}

// --- Parameters, matrices and relative addressing

void TestParameters()
{
    BeginGroup("parameters");
    UseFlatView();
    GLuint program = 0;
    glGenProgramsARB(1, &program);
    glEnable(GL_VERTEX_PROGRAM_ARB);

    std::string envLocal = FlatProgram("MUL result.color, program.env[7], program.local[3];\n");
    if (LoadArb(program, envLocal.c_str())) {
        glProgramEnvParameter4fARB(GL_VERTEX_PROGRAM_ARB, 7, 1.0f, 0.5f, 0.25f, 1.0f);
        glProgramLocalParameter4fARB(GL_VERTEX_PROGRAM_ARB, 3, 0.5f, 1.0f, 1.0f, 1.0f);
        ClearToBlack();
        DrawQuadArrays();
        glFinish();
        CheckPixel("program.env[7] x program.local[3]", WIDTH / 2, HEIGHT / 2, 128, 128, 64);
        glProgramEnvParameter4fARB(GL_VERTEX_PROGRAM_ARB, 7, 0.0f, 1.0f, 0.0f, 1.0f);
        ClearToBlack();
        DrawQuadArrays();
        glFinish();
        CheckPixel("a changed env parameter is sent again", WIDTH / 2, HEIGHT / 2, 0, 255, 0);
    }

    // A program matrix: GL_MATRIX0_ARB scales the colour.
    std::string matrix = FlatProgram("PARAM m[4] = { state.matrix.program[0] };\nDP4 result.color.x, m[0], vertex.color;\n"
                                     "DP4 result.color.y, m[1], vertex.color;\nDP4 result.color.z, m[2], vertex.color;\nMOV result.color.w, 1;\n");
    if (LoadArb(program, matrix.c_str())) {
        glMatrixMode(GL_MATRIX0_ARB);
        glLoadIdentity();
        glScalef(0.5f, 0.25f, 1.0f);
        glMatrixMode(GL_MODELVIEW);
        glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
        ClearToBlack();
        glBegin(GL_QUADS);
        for (int corner = 0; corner < 4; corner++)
            glVertex3fv(&QUAD_POSITIONS[corner * 3]);
        glEnd();
        glFinish();
        CheckPixel("state.matrix.program[0] (GL_MATRIX0_ARB)", WIDTH / 2, HEIGHT / 2, 128, 64, 255);
    }

    // Relative addressing: each corner's vertex.attrib[1].x picks its colour from an array of parameters.
    std::string relative = FlatProgram("PARAM colours[4] = { {1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1}, {1, 1, 1, 1} };\nADDRESS a;\n"
                                       "ARL a.x, vertex.attrib[1].x;\nMOV result.color, colours[a.x + 0];\n");
    if (LoadArb(program, relative.c_str())) {
        glShadeModel(GL_FLAT);
        ClearToBlack();
        glBegin(GL_TRIANGLES);
        const GLfloat corners[2][3][2] = {{{-0.9f, -0.9f}, {-0.1f, -0.9f}, {-0.5f, -0.1f}}, {{0.1f, 0.1f}, {0.9f, 0.1f}, {0.5f, 0.9f}}};
        const float picks[2] = {2.0f, 1.0f};
        for (int triangle = 0; triangle < 2; triangle++) {
            for (const auto &corner : corners[triangle]) {
                glVertexAttrib1fARB(1, picks[triangle]);
                glVertex2f(corner[0], corner[1]);
            }
        }
        glEnd();
        glFinish();
        glShadeModel(GL_SMOOTH);
        CheckPixel("arr[a.x] with a.x 2 (blue)", WIDTH / 4, HEIGHT / 4, 0, 0, 255);
        CheckPixel("arr[a.x] with a.x 1 (green)", WIDTH * 3 / 4, HEIGHT * 3 / 4 - 30, 0, 255, 0);
    }
    glDisable(GL_VERTEX_PROGRAM_ARB);
    glDeleteProgramsARB(1, &program);
}

// --- The instructions the assembler builds from others, on the GPU

void CheckFlatProgram(GLuint program, const char *check, const char *colour, int red, int green, int blue)
{
    std::string text = FlatProgram(colour);
    if (!LoadArb(program, text.c_str())) {
        Report(false, check, "did not load");
        return;
    }
    ClearToBlack();
    DrawQuadArrays();
    glFinish();
    CheckPixel(check, WIDTH / 2, HEIGHT / 2, red, green, blue, 6);
}

void TestInstructions()
{
    BeginGroup("instructions");
    UseFlatView();
    GLuint program = 0;
    glGenProgramsARB(1, &program);
    glEnable(GL_VERTEX_PROGRAM_ARB);
    CheckFlatProgram(program, "FRC, FLR", "TEMP t;\nFRC t.x, 1.25;\nFLR t.y, 1.75;\nMUL t.y, t.y, 0.5;\nMOV t.zw, 1;\nMOV result.color, t;\n", 64, 128, 255);
    CheckFlatProgram(program, "POW, EX2, LG2", "TEMP t;\nPOW t.x, 0.25.x, 0.5.x;\nEX2 t.y, -1.0;\nLG2 t.z, 0.5;\nMUL t.z, t.z, -0.75;\nMOV t.w, 1;\n"
                     "MOV result.color, t;\n", 128, 128, 191);
    CheckFlatProgram(program, "XPD", "TEMP t;\nXPD t.xyz, {1, 0, 0, 0}, {0, 1, 0, 0};\nMOV t.w, 1;\nMOV result.color, t;\n", 0, 0, 255);
    CheckFlatProgram(program, "SWZ, ABS, SUB", "TEMP t;\nSWZ t, {0.25, 0.5, 0.75, 1}, 1, 0, -z, w;\nABS t.z, t.z;\nSUB t.y, t.x, 0.5;\n"
                     "MOV result.color, t;\n", 255, 128, 191);
    CheckFlatProgram(program, "DPH, DST, MIN, MAX, SGE, SLT", "TEMP t;\nDPH t.x, {0.1, 0.1, 0.1, 9}, {1, 1, 1, 0.2};\nDST t.y, {0, 0.5, 9, 9}, {9, 1, 9, 9};\n"
                     "SGE t.z, 0.3, 0.2;\nSLT t.w, 0.3, 0.2;\nMAX t.z, t.z, t.w;\nMIN result.color, t, 1;\n", 128, 128, 255);
    CheckFlatProgram(program, "RCP, RSQ", "TEMP t;\nRCP t.x, 2.0;\nRSQ t.y, 16.0;\nMUL t.y, t.y, 2.0;\nMOV t.zw, 0;\nMOV result.color, t;\n", 128, 128, 0);
    glDisable(GL_VERTEX_PROGRAM_ARB);
    glDeleteProgramsARB(1, &program);
}

// --- Generic attributes and their aliasing

void TestAttributes()
{
    BeginGroup("attributes");
    UseFlatView();
    GLuint program = 0;
    glGenProgramsARB(1, &program);
    glEnable(GL_VERTEX_PROGRAM_ARB);

    // vertex.color read from glVertexAttribPointerARB(3), the generic array the colour aliases.
    std::string fromColor = FlatProgram("MOV result.color, vertex.color;\n");
    const GLubyte purple[16] = {200, 0, 200, 255, 200, 0, 200, 255, 200, 0, 200, 255, 200, 0, 200, 255};
    if (LoadArb(program, fromColor.c_str())) {
        glEnableClientState(GL_VERTEX_ARRAY);
        glVertexPointer(3, GL_FLOAT, 0, QUAD_POSITIONS);
        glVertexAttribPointerARB(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, 0, purple);
        glEnableVertexAttribArrayARB(3);
        ClearToBlack();
        glDrawArrays(GL_QUADS, 0, 4);
        glFinish();
        glDisableVertexAttribArrayARB(3);
        CheckPixel("vertex.color from generic array 3 (normalised bytes)", WIDTH / 2, HEIGHT / 2, 200, 0, 200);
        glColor3f(0.0f, 0.5f, 1.0f);
        ClearToBlack();
        glDrawArrays(GL_QUADS, 0, 4);
        glFinish();
        CheckPixel("vertex.color from glColor (generic array 3 off)", WIDTH / 2, HEIGHT / 2, 0, 128, 255);
        glDisableClientState(GL_VERTEX_ARRAY);
    }

    // A generic attribute of its own (6): an array, then immediate mode, then the current value.
    std::string fromSix = FlatProgram("MOV result.color, vertex.attrib[6];\n");
    const GLfloat orange[16] = {1.0f, 0.5f, 0.0f, 1.0f, 1.0f, 0.5f, 0.0f, 1.0f, 1.0f, 0.5f, 0.0f, 1.0f, 1.0f, 0.5f, 0.0f, 1.0f};
    if (LoadArb(program, fromSix.c_str())) {
        glVertexAttribPointerARB(0, 3, GL_FLOAT, GL_FALSE, 0, QUAD_POSITIONS);
        glEnableVertexAttribArrayARB(0);
        glVertexAttribPointerARB(6, 4, GL_FLOAT, GL_FALSE, 0, orange);
        glEnableVertexAttribArrayARB(6);
        ClearToBlack();
        glDrawArrays(GL_QUADS, 0, 4);
        glFinish();
        glDisableVertexAttribArrayARB(6);
        CheckPixel("vertex.attrib[6] from its array, the position from generic array 0", WIDTH / 2, HEIGHT / 2, 255, 128, 0);
        glDisableVertexAttribArrayARB(0);

        ClearToBlack();
        glBegin(GL_QUADS);
        for (int corner = 0; corner < 4; corner++) {
            glVertexAttrib4fARB(6, 0.0f, 0.25f * static_cast<float>(corner), 1.0f, 1.0f);
            glVertexAttrib3fvARB(0, &QUAD_POSITIONS[corner * 3]);
        }
        glEnd();
        glFinish();
        Pixel left = PixelAt(WIDTH / 2 - 120, HEIGHT / 2 - 120);
        Pixel right = PixelAt(WIDTH / 2 + 120, HEIGHT / 2 + 120);
        char detail[96];
        std::snprintf(detail, sizeof(detail), "green %d at the first corner, %d at the third", left.green, right.green);
        Report(left.blue > 240 && right.blue > 240 && left.green < 40 && right.green > 80, "vertex.attrib[6] per vertex in glBegin/glEnd", detail);

        glVertexAttrib4fARB(6, 0.25f, 0.75f, 0.5f, 1.0f);
        ClearToBlack();
        glBegin(GL_QUADS);
        for (int corner = 0; corner < 4; corner++)
            glVertex3fv(&QUAD_POSITIONS[corner * 3]);
        glEnd();
        glFinish();
        CheckPixel("vertex.attrib[6]'s current value", WIDTH / 2, HEIGHT / 2, 64, 191, 128);
        GLfloat current[4] = {};
        glGetVertexAttribfvARB(6, GL_CURRENT_VERTEX_ATTRIB_ARB, current);
        Report(current[1] == 0.75f, "glGetVertexAttribfvARB reads it back");
    }

    // glVertexAttrib on an aliased attribute sets the conventional current value (2 is the normal).
    glVertexAttrib3fARB(2, 0.0f, 1.0f, 0.0f);
    GLfloat normal[4] = {};
    glGetFloatv(GL_CURRENT_NORMAL, normal);
    Report(normal[1] == 1.0f && normal[2] == 0.0f, "generic attribute 2 is the current normal");
    glNormal3f(0.0f, 0.0f, 1.0f);
    glDisable(GL_VERTEX_PROGRAM_ARB);
    glDeleteProgramsARB(1, &program);
    Report(glGetError() == GL_NO_ERROR, "no errors");
}

// --- Position invariance, two-sided colours, fog, display lists, microcode

void TestModes()
{
    BeginGroup("modes");
    GLuint programs[3] = {};
    glGenProgramsARB(3, programs);

    // A fixed-function depth pass, then a position-invariant program drawing where the depth is equal.
    const char *invariant = "!!ARBvp1.0\nOPTION ARB_position_invariant;\nMOV result.color, {0, 1, 0, 1};\nEND\n";
    if (LoadArb(programs[0], invariant)) {
        glEnable(GL_DEPTH_TEST);
        UseTurnedView();
        ClearToBlack();
        glDisable(GL_VERTEX_PROGRAM_ARB);
        DrawQuadArrays();
        glDepthFunc(GL_EQUAL);
        glEnable(GL_VERTEX_PROGRAM_ARB);
        DrawQuadArrays();
        glFinish();
        glDepthFunc(GL_LESS);
        glDisable(GL_DEPTH_TEST);
        int green = 0;
        int drawn = 0;
        for (int y = REGION_Y; y < REGION_Y + REGION_HEIGHT; y += 4) {
            for (int x = REGION_X; x < REGION_X + REGION_WIDTH; x += 4) {
                Pixel pixel = PixelAt(x, y);
                if (pixel.red != 0 || pixel.green != 0 || pixel.blue != 0)
                    drawn++;
                if (pixel.green > 240 && pixel.red < 16 && pixel.blue < 16)
                    green++;
            }
        }
        char detail[96];
        std::snprintf(detail, sizeof(detail), "%d of %d drawn pixels passed GL_EQUAL", green, drawn);
        Report(drawn > 100 && green * 100 >= drawn * 98, "ARB_position_invariant matches the fixed-function depth", detail);
    }

    // Two-sided colours: a quad drawn clockwise shows result.color.back with GL_VERTEX_PROGRAM_TWO_SIDE_ARB.
    std::string twoSided = FlatProgram("MOV result.color, {1, 0, 0, 1};\nMOV result.color.back, {0, 0, 1, 1};\n");
    if (LoadArb(programs[1], twoSided.c_str())) {
        UseFlatView();
        glEnable(GL_VERTEX_PROGRAM_ARB);
        glEnable(GL_VERTEX_PROGRAM_TWO_SIDE_ARB);
        ClearToBlack();
        glBegin(GL_QUADS);
        for (int corner = 3; corner >= 0; corner--)
            glVertex3fv(&QUAD_POSITIONS[corner * 3]);
        glEnd();
        glFinish();
        Pixel back = PixelAt(WIDTH / 2, HEIGHT / 2);
        char detail[96];
        std::snprintf(detail, sizeof(detail), "(320, 240) is %d %d %d, expected 0 0 255", back.red, back.green, back.blue);
        ReportXemuGap(back.red < 8 && back.green < 8 && back.blue > 247, "a back face takes result.color.back", detail, "lacks two-sided colours");
        glDisable(GL_VERTEX_PROGRAM_TWO_SIDE_ARB);
        ClearToBlack();
        glBegin(GL_QUADS);
        for (int corner = 3; corner >= 0; corner--)
            glVertex3fv(&QUAD_POSITIONS[corner * 3]);
        glEnd();
        glFinish();
        CheckPixel("without two-sided colours the front colour", WIDTH / 2, HEIGHT / 2, 255, 0, 0);
    }

    // A display list that binds a program and sets an env parameter.
    std::string envColour = FlatProgram("MOV result.color, program.env[0];\n");
    if (LoadArb(programs[2], envColour.c_str())) {
        glBindProgramARB(GL_VERTEX_PROGRAM_ARB, 0);
        GLuint list = glGenLists(1);
        glNewList(list, GL_COMPILE);
        glBindProgramARB(GL_VERTEX_PROGRAM_ARB, programs[2]);
        glProgramEnvParameter4fARB(GL_VERTEX_PROGRAM_ARB, 0, 1.0f, 1.0f, 0.0f, 1.0f);
        glEndList();
        glProgramEnvParameter4fARB(GL_VERTEX_PROGRAM_ARB, 0, 0.0f, 0.0f, 0.0f, 1.0f);
        glCallList(list);
        ClearToBlack();
        DrawQuadArrays();
        glFinish();
        CheckPixel("glBindProgramARB and glProgramEnvParameter4fARB in a display list", WIDTH / 2, HEIGHT / 2, 255, 255, 0);
        glDeleteLists(list, 1);
    }

    // glProgramMicrocodeXODK: microcode assembled from NV text with the shader assembler, colour from c[5].
    shader::VertexProgram assembled;
    bool microcode = assembled.Assemble("!!VP1.1\nMOV o[HPOS], v[OPOS];\nMOV o[COL0], c[5];\nEND\n") == shader::AssembleResult::SUCCESS;
    if (microcode) {
        GLuint name = 0;
        glGenProgramsARB(1, &name);
        glProgramMicrocodeXODK(GL_VERTEX_PROGRAM_ARB, name, &assembled.GetInstructions()[0].words[0], static_cast<int>(assembled.GetSlotCount() * 4));
        glBindProgramARB(GL_VERTEX_PROGRAM_ARB, name);
        glProgramEnvParameter4fARB(GL_VERTEX_PROGRAM_ARB, 5, 0.0f, 1.0f, 1.0f, 1.0f);
        ClearToBlack();
        DrawQuadArrays();
        glFinish();
        CheckPixel("glProgramMicrocodeXODK with c[5] from glProgramEnvParameter4fARB", WIDTH / 2, HEIGHT / 2, 0, 255, 255);
        glDeleteProgramsARB(1, &name);
    } else {
        Report(false, "the microcode assembles", assembled.GetDiagnostic().message);
    }
    glDisable(GL_VERTEX_PROGRAM_ARB);
    glDeleteProgramsARB(3, programs);

    // Fixed function still draws as before.
    UseFlatView();
    ClearToBlack();
    glColor3f(1.0f, 1.0f, 1.0f);
    DrawQuadArrays();
    glFinish();
    // The centre is on the diagonal from the red corner to the blue one.
    CheckPixel("fixed function after the programs", WIDTH / 2, HEIGHT / 2, 128, 0, 128, 12);
    Report(glGetError() == GL_NO_ERROR, "no errors");
}

// --- The screenshot

// Fixed-function draws after vertex program draws: the fixed function's matrices and lights stay on the GPU while a
// program runs (its constants load from c0 on), and changes made meanwhile reach the next fixed-function draw.
void TestModeSwitches()
{
    BeginGroup("mode switches");
    // 92 environment parameters (with the 4 rows of the matrix, all 96 registers) loaded, with values unlike any matrix
    // or light.
    const char *everyParameter = "!!ARBvp1.0\n"
                                 "PARAM all[92] = { program.env[0..91] };\n"
                                 "PARAM mvp[4] = { state.matrix.mvp };\n"
                                 "ADDRESS index;\n"
                                 "ARL index.x, vertex.position.z;\n"
                                 "DP4 result.position.x, mvp[0], vertex.position;\n"
                                 "DP4 result.position.y, mvp[1], vertex.position;\n"
                                 "DP4 result.position.z, mvp[2], vertex.position;\n"
                                 "DP4 result.position.w, mvp[3], vertex.position;\n"
                                 "MOV result.color, all[index.x];\n"
                                 "END\n";
    GLuint program = 0;
    glGenProgramsARB(1, &program);
    if (!LoadArb(program, everyParameter)) {
        Report(false, "a program filling all 96 constant registers loads");
        return;
    }
    for (GLuint index = 0; index < 92; index++)
        glProgramEnvParameter4fARB(GL_VERTEX_PROGRAM_ARB, index, 7.0f + static_cast<float>(index), -3.0f, 0.25f, 1.0f);
    const GLfloat direction[4] = {0.36f, 0.48f, 0.8f, 0.0f};
    SetLight(direction, true, 8.0f);
    glEnable(GL_LIGHTING);
    glEnable(GL_LIGHT0);
    glEnable(GL_DEPTH_TEST);
    UseTurnedView();
    ClearToBlack();
    DrawQuadArrays();
    glFinish();
    std::vector<uint32_t> reference = CaptureRegion();

    glEnable(GL_VERTEX_PROGRAM_ARB);
    ClearToBlack();
    DrawQuadArrays();
    glDisable(GL_VERTEX_PROGRAM_ARB);
    ClearToBlack();
    DrawQuadArrays();
    glFinish();
    CompareRegion("fixed-function lighting and transform survive a program's draw", reference, 0);

    // The model-view matrix and the viewport changed while the program ran.
    glMatrixMode(GL_MODELVIEW);
    glRotatef(25.0f, 0.0f, 1.0f, 0.0f);
    glViewport(40, 30, WIDTH - 80, HEIGHT - 60);
    ClearToBlack();
    DrawQuadArrays();
    glFinish();
    std::vector<uint32_t> turned = CaptureRegion();
    glMatrixMode(GL_MODELVIEW);
    glRotatef(-25.0f, 0.0f, 1.0f, 0.0f);
    glViewport(0, 0, WIDTH, HEIGHT);
    glEnable(GL_VERTEX_PROGRAM_ARB);
    ClearToBlack();
    DrawQuadArrays();
    glMatrixMode(GL_MODELVIEW);
    glRotatef(25.0f, 0.0f, 1.0f, 0.0f);
    glViewport(40, 30, WIDTH - 80, HEIGHT - 60);
    DrawQuadArrays();
    glDisable(GL_VERTEX_PROGRAM_ARB);
    ClearToBlack();
    DrawQuadArrays();
    glFinish();
    CompareRegion("a transform changed while a program ran reaches the next fixed-function draw", turned, 0);
    glViewport(0, 0, WIDTH, HEIGHT);
    glDisable(GL_LIGHTING);
    glDisable(GL_DEPTH_TEST);
    glDeleteProgramsARB(1, &program);
}

void DrawShowcase(GLuint program, float angle)
{
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_LIGHTING);
    glEnable(GL_LIGHT0);
    glEnable(GL_VERTEX_PROGRAM_ARB);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, program);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-1.0, 1.0, -0.75, 0.75, 1.0, 10.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glTranslatef(0.0f, 0.0f, -2.5f);
    glRotatef(angle, 0.3f, 1.0f, 0.0f);
    glClearColor(0.1f, 0.1f, 0.2f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    DrawQuadArrays();
    status::DrawOverFrame();
    SDL_GL_SwapWindow(SDL_GL_GetCurrentWindow());
}

void DrainEvents()
{
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        // Only emptying the queue.
    }
}

}  // namespace

int main()
{
    std::printf("gl_vertex_program: running setup\n");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::printf("gl_vertex_program: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_Window *window = SDL_CreateWindow("gl_vertex_program", WIDTH, HEIGHT, SDL_WINDOW_OPENGL);
    SDL_GLContext context = window != nullptr ? SDL_GL_CreateContext(window) : nullptr;
    if (context == nullptr) {
        std::printf("gl_vertex_program: %s\n", SDL_GetError());
        return 1;
    }
    status::Start("gl_vertex_program", 8, status::Display::OVER_GPU);
    TestQueries();
    TestLoading();
    TestTransform();
    TestClipPlanes();
    TestLighting();
    TestParameters();
    TestInstructions();
    TestAttributes();
    TestModes();
    TestModeSwitches();
    std::printf("gl_vertex_program: done, %d passed, %d failed, %d deviations\n", passed, failed, deviations);
    status::Finish();

    GLuint showcase = 0;
    glGenProgramsARB(1, &showcase);
    const GLfloat direction[4] = {0.36f, 0.48f, 0.8f, 0.0f};
    SetLight(direction, true, 20.0f);
    bool loaded = LoadArb(showcase, LIGHTING_PROGRAM);
    float angle = 0.0f;
    for (;;) {
        DrainEvents();
        if (loaded)
            DrawShowcase(showcase, angle);
        angle += 1.0f;
    }
}
