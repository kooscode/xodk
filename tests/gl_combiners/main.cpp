// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The OpenGL pixel pipeline tests on the native context API: NV_register_combiners and NV_register_combiners2 (their
// state, queries and errors; inputs, mappings, scales, biases, dot products, the mux, per-stage constants and the final
// combiner: dot3 bump mapping, specular per pixel and fog through the final combiner), NV_texture_shader and
// NV_texture_shader2 (the stage operations and their consistency: pass-through, cull fragment, dependent reads, offset
// textures for environment-mapped bump mapping, dot products into 2D and cube maps, cube reflections; signed, HILO and
// texture offset formats), and some leftovers (OpenGL ES 1.1's fixed-point aliases, point sprites on texture unit 0,
// GL_TEXTURE_MIN_LOD and _MAX_LOD). Each group prints "gl_combiners: running GROUP", then one line per check: PASS,
// FAIL, or DEVIATION for a check xemu gets wrong (it ignores the texture filter's signed flags and the level-of-detail
// clamps, and lacks the constant-eye reflection), which must print PASS on a console. The title then keeps showing a
// bump-mapped quad. While the checks run the display shows the status screen (tests/common/test_status.hpp) in place of
// the GPU's frames; the frames drawn afterwards carry the status's name, counts and verdict at the top.

#include <GL/gl.h>
#include <GL/glext.h>
#include <GLES/gl.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <xodk.hpp>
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

// The group the checks report under.
const char *currentGroup = "";

void BeginGroup(const char *group)
{
    currentGroup = group;
    std::printf("gl_combiners: running %s\n", group);
    status::Begin("%s", group);
}

void Report(bool ok, const char *check, const char *detail = "")
{
    if (ok)
        passed++;
    else
        failed++;
    status::Report(ok ? status::Verdict::PASS : status::Verdict::FAIL, "gl_combiners: %s %s: %s (%s)\n", ok ? "PASS" : "FAIL", currentGroup, check, detail);
}

// A check xemu gets wrong: a failure is a deviation (gap names what xemu lacks).
void ReportXemuGap(bool ok, const char *check, const char *detail, const char *gap)
{
    if (ok) {
        passed++;
        status::Report(status::Verdict::PASS, "gl_combiners: PASS %s: %s (%s)\n", currentGroup, check, detail);
        return;
    }
    deviations++;
    status::Report(status::Verdict::DEVIATION, "gl_combiners: DEVIATION %s: %s (%s; xemu %s)\n", currentGroup, check, detail, gap);
}

// --- Drawing and reading back

struct Color {
    int red;
    int green;
    int blue;
};

// The colour at GL window coordinates (x, y), once the GPU has drawn everything (glReadPixels waits for it).
Color PixelAt(int x, int y)
{
    uint8_t pixel[4] = {0, 0, 0, 0};
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    return Color{pixel[0], pixel[1], pixel[2]};
}

// Whether the pixel at (x, y) is red, green, blue within tolerance (a negative channel is not checked); detail gets
// what was read.
bool PixelMatches(int x, int y, int red, int green, int blue, int tolerance, char (&detail)[128])
{
    Color pixel = PixelAt(x, y);
    auto near = [tolerance](int value, int expected) {
        return expected < 0 || std::abs(value - expected) <= tolerance;
    };
    std::snprintf(detail, sizeof(detail), "(%d, %d) is %d %d %d, expected %d %d %d", x, y, pixel.red, pixel.green, pixel.blue, red, green, blue);
    return near(pixel.red, red) && near(pixel.green, green) && near(pixel.blue, blue);
}

void CheckPixel(const char *check, int x, int y, int red, int green, int blue, int tolerance = 5)
{
    char detail[128];
    bool ok = PixelMatches(x, y, red, green, blue, tolerance, detail);
    Report(ok, check, detail);
}

void CheckPixelXemuGap(const char *check, int x, int y, int red, int green, int blue, const char *gap, int tolerance = 5)
{
    char detail[128];
    bool ok = PixelMatches(x, y, red, green, blue, tolerance, detail);
    ReportXemuGap(ok, check, detail, gap);
}

void CheckError(const char *check, GLenum expected)
{
    GLenum error = glGetError();
    char detail[48];
    std::snprintf(detail, sizeof(detail), "glGetError 0x%04X, expected 0x%04X", error, expected);
    Report(error == expected, check, detail);
}

void CheckInteger(const char *check, GLint value, GLint expected)
{
    char detail[48];
    std::snprintf(detail, sizeof(detail), "0x%X, expected 0x%X", static_cast<unsigned>(value), static_cast<unsigned>(expected));
    Report(value == expected, check, detail);
}

void CheckFloat(const char *check, GLfloat value, GLfloat expected)
{
    char detail[48];
    std::snprintf(detail, sizeof(detail), "%.4f, expected %.4f", static_cast<double>(value), static_cast<double>(expected));
    Report(std::fabs(value - expected) < 0.001f, check, detail);
}

// Texture coordinates (s, t, r, q) of a quad's four corners (bottom left, bottom right, top right, top left) for each
// unit.
struct QuadCoordinates {
    GLfloat units[4][4][4];
};

// Every unit's coordinates running 0 to 1 across the quad (r 0, q 1).
QuadCoordinates SpreadCoordinates()
{
    QuadCoordinates coordinates{};
    constexpr GLfloat CORNERS[4][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
    for (auto &unit : coordinates.units) {
        for (int corner = 0; corner < 4; corner++) {
            unit[corner][0] = CORNERS[corner][0];
            unit[corner][1] = CORNERS[corner][1];
            unit[corner][2] = 0.0f;
            unit[corner][3] = 1.0f;
        }
    }
    return coordinates;
}

// Sets every corner of unit to (s, t, r, q).
void SetCoordinates(QuadCoordinates &coordinates, int unit, GLfloat s, GLfloat t, GLfloat r, GLfloat q)
{
    for (auto &corner : coordinates.units[unit]) {
        corner[0] = s;
        corner[1] = t;
        corner[2] = r;
        corner[3] = q;
    }
}

// A quad from (x, y) to (x + size, y + size) at eye depth depth, with coordinates on all four units.
void Quad(float x, float y, float size, const QuadCoordinates &coordinates, float depth = 0.0f)
{
    const float corners[4][2] = {{x, y}, {x + size, y}, {x + size, y + size}, {x, y + size}};
    glBegin(GL_QUADS);
    for (int corner = 0; corner < 4; corner++) {
        for (int unit = 3; unit >= 0; unit--) {
            const GLfloat *value = coordinates.units[unit][corner];
            glMultiTexCoord4f(GL_TEXTURE0 + static_cast<GLenum>(unit), value[0], value[1], value[2], value[3]);
        }
        glVertex3f(corners[corner][0], corners[corner][1], depth);
    }
    glEnd();
}

void Quad(float x, float y, float size)
{
    Quad(x, y, size, SpreadCoordinates());
}

// --- Textures

// A new texture object bound to target on the active unit with nearest filtering and clamping to the edge.
GLuint NewTexture(GLenum target)
{
    GLuint name = 0;
    glGenTextures(1, &name);
    glBindTexture(target, name);
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return name;
}

// The four quadrant colours of the test images (bottom left, bottom right, top left, top right), as RGBA bytes.
constexpr uint8_t QUADRANTS[4][4] = {{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {255, 255, 255, 255}};

// An 8 x 8 2D texture of the four quadrants on the active unit.
GLuint QuadrantTexture()
{
    std::vector<uint8_t> image(8 * 8 * 4);
    for (int y = 0; y < 8; y++) {
        for (int x = 0; x < 8; x++) {
            int quadrant = (y >= 4 ? 2 : 0) + (x >= 4 ? 1 : 0);
            std::memcpy(&image[static_cast<size_t>(y * 8 + x) * 4], QUADRANTS[quadrant], 4);
        }
    }
    GLuint texture = NewTexture(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, image.data());
    return texture;
}

// A 4 x 4 2D texture of one RGBA colour on the active unit.
GLuint SolidTexture(uint8_t red, uint8_t green, uint8_t blue, uint8_t alpha = 255)
{
    std::vector<uint8_t> image(4 * 4 * 4);
    for (size_t texel = 0; texel < 16; texel++) {
        image[texel * 4] = red;
        image[texel * 4 + 1] = green;
        image[texel * 4 + 2] = blue;
        image[texel * 4 + 3] = alpha;
    }
    GLuint texture = NewTexture(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, image.data());
    return texture;
}

// A 4 x 4 2D texture of internalFormat with every texel the components given (format and GL_BYTE).
GLuint SignedTexture(GLint internalFormat, GLenum format, std::initializer_list<int8_t> components)
{
    std::vector<int8_t> image;
    for (int texel = 0; texel < 16; texel++)
        image.insert(image.end(), components);
    GLuint texture = NewTexture(GL_TEXTURE_2D);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, internalFormat, 4, 4, 0, format, GL_BYTE, image.data());
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    return texture;
}

// The cube map faces' colours: +X red, -X cyan, +Y green, -Y magenta, +Z blue, -Z yellow.
constexpr uint8_t FACE_COLORS[6][3] = {{255, 0, 0}, {0, 255, 255}, {0, 255, 0}, {255, 0, 255}, {0, 0, 255}, {255, 255, 0}};

GLuint FaceCubeMap()
{
    GLuint texture = NewTexture(GL_TEXTURE_CUBE_MAP);
    for (int face = 0; face < 6; face++) {
        std::vector<uint8_t> image(4 * 4 * 4);
        for (size_t texel = 0; texel < 16; texel++) {
            std::memcpy(&image[texel * 4], FACE_COLORS[face], 3);
            image[texel * 4 + 3] = 255;
        }
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + static_cast<GLenum>(face), 0, GL_RGBA8, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, image.data());
    }
    return texture;
}

// --- State between checks

// The register combiners back at their initial state (NV_register_combiners tables 5 and 6), off.
void ResetCombiners()
{
    for (GLenum stage = GL_COMBINER0_NV; stage < GL_COMBINER0_NV + 8; stage++) {
        for (GLenum portion : {GL_RGB, GL_ALPHA}) {
            GLenum usage = portion;
            glCombinerInputNV(stage, portion, GL_VARIABLE_A_NV, GL_PRIMARY_COLOR_NV, GL_UNSIGNED_IDENTITY_NV, usage);
            glCombinerInputNV(stage, portion, GL_VARIABLE_B_NV, GL_ZERO, GL_UNSIGNED_INVERT_NV, usage);
            glCombinerInputNV(stage, portion, GL_VARIABLE_C_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, usage);
            glCombinerInputNV(stage, portion, GL_VARIABLE_D_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, usage);
            glCombinerOutputNV(stage, portion, GL_DISCARD_NV, GL_DISCARD_NV, GL_SPARE0_NV, GL_NONE, GL_NONE, GL_FALSE, GL_FALSE, GL_FALSE);
        }
    }
    glFinalCombinerInputNV(GL_VARIABLE_A_NV, GL_FOG, GL_UNSIGNED_IDENTITY_NV, GL_ALPHA);
    glFinalCombinerInputNV(GL_VARIABLE_B_NV, GL_SPARE0_PLUS_SECONDARY_COLOR_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glFinalCombinerInputNV(GL_VARIABLE_C_NV, GL_FOG, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glFinalCombinerInputNV(GL_VARIABLE_D_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glFinalCombinerInputNV(GL_VARIABLE_E_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glFinalCombinerInputNV(GL_VARIABLE_F_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glFinalCombinerInputNV(GL_VARIABLE_G_NV, GL_SPARE0_NV, GL_UNSIGNED_IDENTITY_NV, GL_ALPHA);
    glCombinerParameteriNV(GL_NUM_GENERAL_COMBINERS_NV, 1);
    glCombinerParameteriNV(GL_COLOR_SUM_CLAMP_NV, GL_TRUE);
    glDisable(GL_REGISTER_COMBINERS_NV);
    glDisable(GL_PER_STAGE_CONSTANTS_NV);
}

// Every unit's texture shader back at its initial state, off.
void ResetTextureShaders()
{
    static const GLint CULL_MODES[4] = {GL_GEQUAL, GL_GEQUAL, GL_GEQUAL, GL_GEQUAL};
    static const GLfloat IDENTITY[4] = {1.0f, 0.0f, 0.0f, 1.0f};
    for (int unit = 3; unit >= 0; unit--) {
        glActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(unit));
        glTexEnvi(GL_TEXTURE_SHADER_NV, GL_SHADER_OPERATION_NV, GL_NONE);
        glTexEnviv(GL_TEXTURE_SHADER_NV, GL_CULL_MODES_NV, CULL_MODES);
        glTexEnvi(GL_TEXTURE_SHADER_NV, GL_RGBA_UNSIGNED_DOT_PRODUCT_MAPPING_NV, GL_UNSIGNED_IDENTITY_NV);
        glTexEnvfv(GL_TEXTURE_SHADER_NV, GL_OFFSET_TEXTURE_MATRIX_NV, IDENTITY);
        glTexEnvf(GL_TEXTURE_SHADER_NV, GL_OFFSET_TEXTURE_SCALE_NV, 1.0f);
        glTexEnvf(GL_TEXTURE_SHADER_NV, GL_OFFSET_TEXTURE_BIAS_NV, 0.0f);
        if (unit > 0)
            glTexEnvi(GL_TEXTURE_SHADER_NV, GL_PREVIOUS_TEXTURE_INPUT_NV, GL_TEXTURE0);
    }
    glDisable(GL_TEXTURE_SHADER_NV);
}

// A window projection (x 0 to 640, y 0 to 480 up), white vertices without secondary colour, texturing, fog, clip planes,
// combiners and texture shaders off, the default environments, a black frame.
void ResetState()
{
    glViewport(0, 0, WIDTH, HEIGHT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0.0, WIDTH, 0.0, HEIGHT, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    for (int unit = 3; unit >= 0; unit--) {
        glActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(unit));
        glDisable(GL_TEXTURE_2D);
        glDisable(GL_TEXTURE_CUBE_MAP);
        glBindTexture(GL_TEXTURE_2D, 0);
        glBindTexture(GL_TEXTURE_CUBE_MAP, 0);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    }
    ResetTextureShaders();
    ResetCombiners();
    glDisable(GL_FOG);
    glDisable(GL_CLIP_PLANE0);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_POINT_SPRITE);
    glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
    glSecondaryColor3f(0.0f, 0.0f, 0.0f);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glGetError();
}

// --- Register combiners: state, queries and errors

void TestCombinerState()
{
    BeginGroup("register combiner state");
    ResetState();
    const char *extensions = reinterpret_cast<const char *>(glGetString(GL_EXTENSIONS));
    for (const char *name : {"GL_NV_register_combiners ", "GL_NV_register_combiners2 ", "GL_NV_texture_shader ", "GL_NV_texture_shader2"}) {
        char check[64];
        std::snprintf(check, sizeof(check), "GL_EXTENSIONS lists %s", name);
        Report(extensions != nullptr && std::strstr(extensions, name) != nullptr, check);
    }
    GLint value = 0;
    glGetIntegerv(GL_MAX_GENERAL_COMBINERS_NV, &value);
    CheckInteger("GL_MAX_GENERAL_COMBINERS_NV", value, 8);
    glGetIntegerv(GL_NUM_GENERAL_COMBINERS_NV, &value);
    CheckInteger("GL_NUM_GENERAL_COMBINERS_NV starts at 1", value, 1);
    GLboolean clamp = GL_FALSE;
    glGetBooleanv(GL_COLOR_SUM_CLAMP_NV, &clamp);
    Report(clamp == GL_TRUE, "GL_COLOR_SUM_CLAMP_NV starts on");
    Report(glIsEnabled(GL_REGISTER_COMBINERS_NV) == GL_FALSE, "GL_REGISTER_COMBINERS_NV starts off");
    glGetFinalCombinerInputParameterivNV(GL_VARIABLE_A_NV, GL_COMBINER_INPUT_NV, &value);
    CheckInteger("final A is GL_FOG", value, GL_FOG);
    glGetFinalCombinerInputParameterivNV(GL_VARIABLE_A_NV, GL_COMBINER_COMPONENT_USAGE_NV, &value);
    CheckInteger("final A reads alpha", value, GL_ALPHA);
    glGetFinalCombinerInputParameterivNV(GL_VARIABLE_B_NV, GL_COMBINER_INPUT_NV, &value);
    CheckInteger("final B is spare 0 plus secondary colour", value, GL_SPARE0_PLUS_SECONDARY_COLOR_NV);
    glGetCombinerInputParameterivNV(GL_COMBINER3_NV, GL_RGB, GL_VARIABLE_B_NV, GL_COMBINER_MAPPING_NV, &value);
    CheckInteger("stage 3 RGB B maps unsigned invert", value, GL_UNSIGNED_INVERT_NV);
    glGetCombinerOutputParameterivNV(GL_COMBINER0_NV, GL_ALPHA, GL_COMBINER_SUM_OUTPUT_NV, &value);
    CheckInteger("stage 0 alpha sum goes to spare 0", value, GL_SPARE0_NV);

    glCombinerOutputNV(GL_COMBINER2_NV, GL_RGB, GL_SPARE1_NV, GL_TEXTURE1_ARB, GL_DISCARD_NV, GL_SCALE_BY_TWO_NV, GL_BIAS_BY_NEGATIVE_ONE_HALF_NV,
                       GL_TRUE, GL_FALSE, GL_TRUE);
    CheckError("glCombinerOutputNV", GL_NO_ERROR);
    glGetCombinerOutputParameterivNV(GL_COMBINER2_NV, GL_RGB, GL_COMBINER_CD_OUTPUT_NV, &value);
    CheckInteger("output read back: CD", value, GL_TEXTURE1_ARB);
    glGetCombinerOutputParameterivNV(GL_COMBINER2_NV, GL_RGB, GL_COMBINER_BIAS_NV, &value);
    CheckInteger("output read back: bias", value, GL_BIAS_BY_NEGATIVE_ONE_HALF_NV);
    glGetCombinerOutputParameterivNV(GL_COMBINER2_NV, GL_RGB, GL_COMBINER_AB_DOT_PRODUCT_NV, &value);
    CheckInteger("output read back: AB dot product", value, GL_TRUE);
    static const GLfloat STAGE_COLOR[4] = {0.25f, 0.5f, 0.75f, 1.0f};
    glCombinerStageParameterfvNV(GL_COMBINER5_NV, GL_CONSTANT_COLOR1_NV, STAGE_COLOR);
    GLfloat color[4] = {};
    glGetCombinerStageParameterfvNV(GL_COMBINER5_NV, GL_CONSTANT_COLOR1_NV, color);
    CheckFloat("per-stage constant read back", color[2], 0.75f);
    static const GLfloat GLOBAL_COLOR[4] = {0.5f, 2.0f, -1.0f, 0.25f};
    glCombinerParameterfvNV(GL_CONSTANT_COLOR0_NV, GLOBAL_COLOR);
    glGetFloatv(GL_CONSTANT_COLOR0_NV, color);
    CheckFloat("constant colour clamped to 1", color[1], 1.0f);
    CheckFloat("constant colour clamped to 0", color[2], 0.0f);

    glCombinerInputNV(GL_COMBINER0_NV, GL_RGB, GL_VARIABLE_A_NV, GL_TEXTURE0_ARB, GL_SIGNED_IDENTITY_NV, GL_BLUE);
    CheckError("RGB portion reading blue: GL_INVALID_OPERATION", GL_INVALID_OPERATION);
    glCombinerInputNV(GL_COMBINER0_NV, GL_ALPHA, GL_VARIABLE_A_NV, GL_TEXTURE0_ARB, GL_SIGNED_IDENTITY_NV, GL_RGB);
    CheckError("alpha portion reading RGB: GL_INVALID_OPERATION", GL_INVALID_OPERATION);
    glCombinerInputNV(GL_COMBINER0_NV, GL_RGB, GL_VARIABLE_A_NV, GL_FOG, GL_UNSIGNED_IDENTITY_NV, GL_ALPHA);
    CheckError("fog alpha in a general combiner: GL_INVALID_OPERATION", GL_INVALID_OPERATION);
    glCombinerInputNV(GL_COMBINER0_NV, GL_RGB, GL_VARIABLE_A_NV, GL_E_TIMES_F_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    CheckError("E times F in a general combiner: GL_INVALID_ENUM", GL_INVALID_ENUM);
    glCombinerOutputNV(GL_COMBINER0_NV, GL_ALPHA, GL_SPARE1_NV, GL_DISCARD_NV, GL_DISCARD_NV, GL_NONE, GL_NONE, GL_TRUE, GL_FALSE, GL_FALSE);
    CheckError("alpha dot product: GL_INVALID_VALUE", GL_INVALID_VALUE);
    glCombinerOutputNV(GL_COMBINER0_NV, GL_RGB, GL_DISCARD_NV, GL_DISCARD_NV, GL_SPARE0_NV, GL_SCALE_BY_ONE_HALF_NV, GL_BIAS_BY_NEGATIVE_ONE_HALF_NV,
                       GL_FALSE, GL_FALSE, GL_FALSE);
    CheckError("half scale with bias: GL_INVALID_OPERATION", GL_INVALID_OPERATION);
    glCombinerOutputNV(GL_COMBINER0_NV, GL_RGB, GL_SPARE0_NV, GL_DISCARD_NV, GL_SPARE0_NV, GL_NONE, GL_NONE, GL_FALSE, GL_FALSE, GL_FALSE);
    CheckError("two outputs to spare 0: GL_INVALID_OPERATION", GL_INVALID_OPERATION);
    glCombinerParameteriNV(GL_NUM_GENERAL_COMBINERS_NV, 9);
    CheckError("nine general combiners: GL_INVALID_VALUE", GL_INVALID_VALUE);
    glFinalCombinerInputNV(GL_VARIABLE_G_NV, GL_SPARE0_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    CheckError("final G reading RGB: GL_INVALID_OPERATION", GL_INVALID_OPERATION);
    glFinalCombinerInputNV(GL_VARIABLE_A_NV, GL_SPARE0_PLUS_SECONDARY_COLOR_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    CheckError("final A reading spare 0 plus secondary: GL_INVALID_OPERATION", GL_INVALID_OPERATION);
    glFinalCombinerInputNV(GL_VARIABLE_B_NV, GL_SPARE0_NV, GL_EXPAND_NORMAL_NV, GL_RGB);
    CheckError("final combiner expand mapping: GL_INVALID_ENUM", GL_INVALID_ENUM);
    glCombinerStageParameterfvNV(GL_COMBINER0_NV + 8, GL_CONSTANT_COLOR0_NV, STAGE_COLOR);
    CheckError("a ninth stage's constant: GL_INVALID_ENUM", GL_INVALID_ENUM);
}

// --- Register combiners: scenes (T3.4)

// Sets one variable of a general combiner portion.
void Input(GLenum stage, GLenum portion, GLenum variable, GLenum input, GLenum mapping = GL_UNSIGNED_IDENTITY_NV, GLenum usage = 0)
{
    glCombinerInputNV(stage, portion, variable, input, mapping, usage != 0 ? usage : portion);
}

// Stage's portion computes A x 1 + C x 1 into spare 0 (B and D one).
void SumInto(GLenum stage, GLenum portion, GLenum a, GLenum aMapping, GLenum c, GLenum cMapping, GLenum scale = GL_NONE, GLenum bias = GL_NONE)
{
    Input(stage, portion, GL_VARIABLE_A_NV, a, aMapping);
    Input(stage, portion, GL_VARIABLE_B_NV, GL_ZERO, GL_UNSIGNED_INVERT_NV);
    Input(stage, portion, GL_VARIABLE_C_NV, c, cMapping);
    Input(stage, portion, GL_VARIABLE_D_NV, GL_ZERO, GL_UNSIGNED_INVERT_NV);
    glCombinerOutputNV(stage, portion, GL_DISCARD_NV, GL_DISCARD_NV, GL_SPARE0_NV, scale, bias, GL_FALSE, GL_FALSE, GL_FALSE);
}

void SetConstant(GLenum name, GLfloat red, GLfloat green, GLfloat blue, GLfloat alpha = 1.0f)
{
    const GLfloat color[4] = {red, green, blue, alpha};
    glCombinerParameterfvNV(name, color);
}

// All eight general combiners in one chain (NV_register_combiners2's per-stage constants): stage N adds its own constant
// colour 0, 2^N / 255, to spare 0, so the result's red is 2^count - 1 exactly when every stage of the chain ran once with
// its own constant; a stage missing, run twice or given another's constant leaves a different bit pattern. The same
// chain on the alpha portion, which the NV2A runs apart from RGB, is read through the final combiner's D as grey.
void ChainStages(int count, GLenum portion)
{
    // ResetCombiners switches the per-stage constants off; the global constant 0 is set to a value no chain produces,
    // so a stage reading it instead of its own shows.
    glEnable(GL_PER_STAGE_CONSTANTS_NV);
    SetConstant(GL_CONSTANT_COLOR0_NV, 0.0f, 0.5f, 0.0f, 0.5f);
    glCombinerParameteriNV(GL_NUM_GENERAL_COMBINERS_NV, count);
    for (int stage = 0; stage < count; stage++) {
        GLenum combiner = GL_COMBINER0_NV + static_cast<GLenum>(stage);
        GLfloat step = static_cast<GLfloat>(1 << stage) / 255.0f;
        const GLfloat constant[4] = {step, 0.0f, 0.0f, step};
        glCombinerStageParameterfvNV(combiner, GL_CONSTANT_COLOR0_NV, constant);
        // Spare 0 times one, plus the stage's constant times one; the first stage starts from zero.
        Input(combiner, portion, GL_VARIABLE_A_NV, stage == 0 ? GL_ZERO : GL_SPARE0_NV);
        Input(combiner, portion, GL_VARIABLE_B_NV, GL_ZERO, GL_UNSIGNED_INVERT_NV);
        Input(combiner, portion, GL_VARIABLE_C_NV, GL_CONSTANT_COLOR0_NV);
        Input(combiner, portion, GL_VARIABLE_D_NV, GL_ZERO, GL_UNSIGNED_INVERT_NV);
        glCombinerOutputNV(combiner, portion, GL_DISCARD_NV, GL_DISCARD_NV, GL_SPARE0_NV, GL_NONE, GL_NONE, GL_FALSE, GL_FALSE, GL_FALSE);
    }
}

// The final combiner outputs spare 0 alone (its default blends in the fog colour that other groups set), RGB as it is or
// spare 0's alpha replicated.
void OutputSpareZero(GLenum usage)
{
    glFinalCombinerInputNV(GL_VARIABLE_A_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glFinalCombinerInputNV(GL_VARIABLE_B_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glFinalCombinerInputNV(GL_VARIABLE_C_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glFinalCombinerInputNV(GL_VARIABLE_D_NV, GL_SPARE0_NV, GL_UNSIGNED_IDENTITY_NV, usage);
}

void TestFullChain()
{
    BeginGroup("all eight general combiners");
    ResetState();
    glEnable(GL_REGISTER_COMBINERS_NV);
    glEnable(GL_PER_STAGE_CONSTANTS_NV);
    float x = 20.0f;
    for (int count = 1; count <= 8; count++) {
        ResetCombiners();
        glEnable(GL_REGISTER_COMBINERS_NV);
        ChainStages(count, GL_RGB);
        OutputSpareZero(GL_RGB);
        Quad(x, 300.0f, 32.0f);
        int expected = (1 << count) - 1;
        char name[64];
        std::snprintf(name, sizeof(name), "RGB chain of %d general combiner%s", count, count == 1 ? "" : "s");
        CheckPixel(name, static_cast<int>(x) + 16, 316, expected, 0, 0, 1);
        x += 40.0f;
    }
    // The alpha portion: the chain's alpha, replicated to RGB by the final combiner's D. Seven stages (127), since a
    // saturated 1.0 would also read as 255.
    ResetCombiners();
    glEnable(GL_REGISTER_COMBINERS_NV);
    ChainStages(7, GL_ALPHA);
    OutputSpareZero(GL_ALPHA);
    Quad(x, 300.0f, 32.0f);
    CheckPixel("alpha chain of 7 general combiners", static_cast<int>(x) + 16, 316, 127, 127, 127, 1);
    glDisable(GL_PER_STAGE_CONSTANTS_NV);
    CheckError("no error after the full chain", GL_NO_ERROR);
}

// Titles take turns between a few wirings and send each whole again before its draws: a wiring drawn before is
// built from the set-up kept for it (with the constants as they are now), and fixed-function draws in between keep
// theirs.
void TestKeptWirings()
{
    BeginGroup("register combiner wirings taken in turn");
    ResetState();
    // Wiring A: spare 0 is constant colour 0. Wiring B: spare 0 is the primary colour.
    auto wireConstant = []() {
        SumInto(GL_COMBINER0_NV, GL_RGB, GL_CONSTANT_COLOR0_NV, GL_UNSIGNED_IDENTITY_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV);
        OutputSpareZero(GL_RGB);
    };
    auto wirePrimary = []() {
        SumInto(GL_COMBINER0_NV, GL_RGB, GL_PRIMARY_COLOR_NV, GL_UNSIGNED_IDENTITY_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV);
        OutputSpareZero(GL_RGB);
    };
    const GLfloat constants[3][3] = {{0.8f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.8f}, {0.4f, 0.4f, 0.0f}};
    float x = 20.0f;
    for (int turn = 0; turn < 3; turn++) {
        glEnable(GL_REGISTER_COMBINERS_NV);
        wireConstant();
        SetConstant(GL_CONSTANT_COLOR0_NV, constants[turn][0], constants[turn][1], constants[turn][2]);
        glColor3f(0.0f, 0.6f, 0.0f);
        Quad(x, 300.0f, 32.0f);
        char name[64];
        std::snprintf(name, sizeof(name), "turn %d: constant wiring takes the current constant", turn + 1);
        CheckPixel(name, static_cast<int>(x) + 16, 316, static_cast<int>(constants[turn][0] * 255.0f + 0.5f),
                   static_cast<int>(constants[turn][1] * 255.0f + 0.5f), static_cast<int>(constants[turn][2] * 255.0f + 0.5f), 2);
        x += 40.0f;
        wirePrimary();
        Quad(x, 300.0f, 32.0f);
        std::snprintf(name, sizeof(name), "turn %d: primary colour wiring", turn + 1);
        CheckPixel(name, static_cast<int>(x) + 16, 316, 0, 153, 0, 2);
        x += 40.0f;
        glDisable(GL_REGISTER_COMBINERS_NV);
        glColor3f(0.6f, 0.6f, 0.6f);
        Quad(x, 300.0f, 32.0f);
        std::snprintf(name, sizeof(name), "turn %d: fixed function in between", turn + 1);
        CheckPixel(name, static_cast<int>(x) + 16, 316, 153, 153, 153, 2);
        x += 40.0f;
    }
    CheckError("no error after the wirings in turn", GL_NO_ERROR);
}

// More wirings in turn than the GL keeps (CombinerWirings): each still draws its own result at every turn, the ones
// that lost their slot included.
void TestManyWiringsInTurn()
{
    BeginGroup("more register combiner wirings in turn than are kept");
    ResetState();
    glEnable(GL_REGISTER_COMBINERS_NV);
    constexpr int WIRINGS = 40;
    SetConstant(GL_CONSTANT_COLOR0_NV, 0.8f, 0.4f, 0.2f);
    glColor3f(0.2f, 0.4f, 0.8f);
    int failures = 0;
    for (int turn = 0; turn < 3; turn++) {
        for (int wiring = 0; wiring < WIRINGS; wiring++) {
            // The wirings differ in their stage count and in what the last stage puts in spare 0: the constant or the
            // primary colour.
            int stages = 1 + wiring / 2 % 8;
            bool constant = wiring % 2 == 0;
            // 40 wirings from 16 shapes would repeat: the mapping of an unused input of stage 0's alpha tells them apart.
            GLenum spareMapping = wiring < 16 ? GL_UNSIGNED_IDENTITY_NV : wiring < 32 ? GL_UNSIGNED_INVERT_NV : GL_EXPAND_NORMAL_NV;
            glCombinerParameteriNV(GL_NUM_GENERAL_COMBINERS_NV, stages);
            GLenum last = static_cast<GLenum>(GL_COMBINER0_NV + stages - 1);
            SumInto(last, GL_RGB, constant ? GL_CONSTANT_COLOR0_NV : GL_PRIMARY_COLOR_NV, GL_UNSIGNED_IDENTITY_NV, GL_ZERO,
                    GL_UNSIGNED_IDENTITY_NV);
            glCombinerInputNV(GL_COMBINER0_NV, GL_ALPHA, GL_VARIABLE_D_NV, GL_ZERO, spareMapping, GL_ALPHA);
            OutputSpareZero(GL_RGB);
            float x = 20.0f + 14.0f * static_cast<float>(wiring);
            float y = 340.0f + 14.0f * static_cast<float>(turn);
            Quad(x, y, 12.0f);
            char pixel[128];
            if (!PixelMatches(static_cast<int>(x) + 6, static_cast<int>(y) + 6, constant ? 204 : 51, 102, constant ? 51 : 204, 2, pixel))
                failures++;
        }
    }
    char detail[48];
    std::snprintf(detail, sizeof(detail), "%d of 120 quads wrong", failures);
    Report(failures == 0, "40 wirings in turn, three turns: each draws its own colour", detail);
    glCombinerParameteriNV(GL_NUM_GENERAL_COMBINERS_NV, 1);
    CheckError("no error after the many wirings", GL_NO_ERROR);
}

void TestCombinerBasics()
{
    BeginGroup("register combiner arithmetic");
    ResetState();
    glEnable(GL_REGISTER_COMBINERS_NV);
    // The initial state: the primary colour through, plus the secondary colour in the final combiner.
    glColor3f(0.2f, 0.4f, 0.6f);
    Quad(20.0f, 400.0f, 32.0f);
    glSecondaryColor3f(0.2f, 0.2f, 0.2f);
    Quad(60.0f, 400.0f, 32.0f);
    glSecondaryColor3f(0.0f, 0.0f, 0.0f);
    CheckPixel("initial state passes the primary colour", 36, 416, 51, 102, 153);
    CheckPixel("initial final combiner adds the secondary colour", 76, 416, 102, 153, 204);

    // Constants, the expand mapping and the sum: (2 x 0.25 - 1) + 1 = 0.5.
    SetConstant(GL_CONSTANT_COLOR0_NV, 1.0f, 0.5f, 0.0f);
    SumInto(GL_COMBINER0_NV, GL_RGB, GL_CONSTANT_COLOR0_NV, GL_UNSIGNED_IDENTITY_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV);
    Quad(100.0f, 400.0f, 32.0f);
    CheckPixel("constant colour 0", 116, 416, 255, 128, 0);
    SetConstant(GL_CONSTANT_COLOR0_NV, 0.25f, 0.25f, 0.25f);
    SetConstant(GL_CONSTANT_COLOR1_NV, 1.0f, 0.0f, 0.5f);
    SumInto(GL_COMBINER0_NV, GL_RGB, GL_CONSTANT_COLOR0_NV, GL_EXPAND_NORMAL_NV, GL_CONSTANT_COLOR1_NV, GL_UNSIGNED_IDENTITY_NV);
    Quad(140.0f, 400.0f, 32.0f);
    // Red 2 x 0.25 - 1 + 1 = 0.5; green -0.5 + 0 clamps to 0; blue -0.5 + 0.5 = 0.
    CheckPixel("expand normal plus constant 1", 156, 416, 128, 0, 0);
    SumInto(GL_COMBINER0_NV, GL_RGB, GL_CONSTANT_COLOR0_NV, GL_HALF_BIAS_NEGATE_NV, GL_CONSTANT_COLOR1_NV, GL_SIGNED_NEGATE_NV);
    Quad(180.0f, 400.0f, 32.0f);
    // Red 0.5 - 0.25 - 1 clamps to 0; green 0.25 - 0 = 0.25; blue 0.25 - 0.5 clamps to 0.
    CheckPixel("half bias negate plus signed negate", 196, 416, 0, 64, 0);

    // Output scales and biases.
    struct ScaleCase {
        const char *name;
        GLenum scale;
        GLenum bias;
        float input;
        int expected;
    };
    const ScaleCase cases[] = {
        {"scale by two", GL_SCALE_BY_TWO_NV, GL_NONE, 0.3f, 154},
        {"bias by -1/2", GL_NONE, GL_BIAS_BY_NEGATIVE_ONE_HALF_NV, 0.75f, 64},
        {"bias, then scale by two", GL_SCALE_BY_TWO_NV, GL_BIAS_BY_NEGATIVE_ONE_HALF_NV, 0.75f, 128},
        {"scale by four", GL_SCALE_BY_FOUR_NV, GL_NONE, 0.2f, 204},
        {"scale by one half", GL_SCALE_BY_ONE_HALF_NV, GL_NONE, 0.8f, 102},
    };
    float x = 20.0f;
    for (const ScaleCase &scaleCase : cases) {
        SetConstant(GL_CONSTANT_COLOR0_NV, scaleCase.input, scaleCase.input, scaleCase.input);
        SumInto(GL_COMBINER0_NV, GL_RGB, GL_CONSTANT_COLOR0_NV, GL_UNSIGNED_IDENTITY_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, scaleCase.scale,
                scaleCase.bias);
        Quad(x, 350.0f, 32.0f);
        CheckPixel(scaleCase.name, static_cast<int>(x) + 16, 366, scaleCase.expected, scaleCase.expected, scaleCase.expected);
        x += 40.0f;
    }

    // The mux: CD where spare 0's alpha is 1/2 or more, else AB.
    glCombinerParameteriNV(GL_NUM_GENERAL_COMBINERS_NV, 2);
    SetConstant(GL_CONSTANT_COLOR0_NV, 1.0f, 0.0f, 0.0f, 1.0f);
    for (float alpha : {0.75f, 0.25f}) {
        SetConstant(GL_CONSTANT_COLOR1_NV, 0.0f, 1.0f, 0.0f, alpha);
        SumInto(GL_COMBINER0_NV, GL_ALPHA, GL_CONSTANT_COLOR1_NV, GL_UNSIGNED_IDENTITY_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV);
        Input(GL_COMBINER1_NV, GL_RGB, GL_VARIABLE_A_NV, GL_CONSTANT_COLOR0_NV);
        Input(GL_COMBINER1_NV, GL_RGB, GL_VARIABLE_B_NV, GL_ZERO, GL_UNSIGNED_INVERT_NV);
        Input(GL_COMBINER1_NV, GL_RGB, GL_VARIABLE_C_NV, GL_CONSTANT_COLOR1_NV);
        Input(GL_COMBINER1_NV, GL_RGB, GL_VARIABLE_D_NV, GL_ZERO, GL_UNSIGNED_INVERT_NV);
        glCombinerOutputNV(GL_COMBINER1_NV, GL_RGB, GL_DISCARD_NV, GL_DISCARD_NV, GL_SPARE0_NV, GL_NONE, GL_NONE, GL_FALSE, GL_FALSE, GL_TRUE);
        Quad(x, 350.0f, 32.0f);
        bool high = alpha > 0.5f;
        CheckPixel(high ? "mux takes CD at alpha 3/4" : "mux takes AB at alpha 1/4", static_cast<int>(x) + 16, 366, high ? 0 : 255, high ? 255 : 0, 0);
        x += 40.0f;
    }

    // NV_register_combiners2: each stage's own constant colour 0, or the global one for both.
    ResetCombiners();
    glEnable(GL_REGISTER_COMBINERS_NV);
    glCombinerParameteriNV(GL_NUM_GENERAL_COMBINERS_NV, 2);
    SetConstant(GL_CONSTANT_COLOR0_NV, 0.0f, 0.0f, 0.5f);
    const GLfloat STAGE_0[4] = {0.5f, 0.0f, 0.0f, 1.0f};
    const GLfloat STAGE_1[4] = {0.0f, 0.5f, 0.0f, 1.0f};
    glCombinerStageParameterfvNV(GL_COMBINER0_NV, GL_CONSTANT_COLOR0_NV, STAGE_0);
    glCombinerStageParameterfvNV(GL_COMBINER1_NV, GL_CONSTANT_COLOR0_NV, STAGE_1);
    SumInto(GL_COMBINER0_NV, GL_RGB, GL_CONSTANT_COLOR0_NV, GL_UNSIGNED_IDENTITY_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV);
    SumInto(GL_COMBINER1_NV, GL_RGB, GL_SPARE0_NV, GL_UNSIGNED_IDENTITY_NV, GL_CONSTANT_COLOR0_NV, GL_UNSIGNED_IDENTITY_NV);
    glEnable(GL_PER_STAGE_CONSTANTS_NV);
    Quad(20.0f, 300.0f, 32.0f);
    glDisable(GL_PER_STAGE_CONSTANTS_NV);
    Quad(60.0f, 300.0f, 32.0f);
    CheckPixel("per-stage constants", 36, 316, 128, 128, 0);
    CheckPixel("global constant in every stage", 76, 316, 0, 0, 255);

    // The final combiner's E x F: A 0, so (1 - A) x C + D = 0 + E x F.
    ResetCombiners();
    glEnable(GL_REGISTER_COMBINERS_NV);
    SetConstant(GL_CONSTANT_COLOR0_NV, 0.5f, 0.5f, 0.5f);
    SetConstant(GL_CONSTANT_COLOR1_NV, 0.5f, 1.0f, 0.0f);
    glFinalCombinerInputNV(GL_VARIABLE_A_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glFinalCombinerInputNV(GL_VARIABLE_B_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glFinalCombinerInputNV(GL_VARIABLE_C_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glFinalCombinerInputNV(GL_VARIABLE_D_NV, GL_E_TIMES_F_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glFinalCombinerInputNV(GL_VARIABLE_E_NV, GL_CONSTANT_COLOR0_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glFinalCombinerInputNV(GL_VARIABLE_F_NV, GL_CONSTANT_COLOR1_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    Quad(100.0f, 300.0f, 32.0f);
    CheckPixel("final combiner E times F", 116, 316, 64, 128, 0);

    // A display list keeps the combiner commands.
    ResetCombiners();
    glEnable(GL_REGISTER_COMBINERS_NV);
    SumInto(GL_COMBINER0_NV, GL_RGB, GL_CONSTANT_COLOR0_NV, GL_UNSIGNED_IDENTITY_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV);
    GLuint list = glGenLists(1);
    glNewList(list, GL_COMPILE);
    SetConstant(GL_CONSTANT_COLOR0_NV, 0.0f, 1.0f, 0.0f);
    glEndList();
    SetConstant(GL_CONSTANT_COLOR0_NV, 1.0f, 0.0f, 0.0f);
    glCallList(list);
    Quad(140.0f, 300.0f, 32.0f);
    CheckPixel("constant colour from a display list", 156, 316, 0, 255, 0);
    glDeleteLists(list, 1);

    // Off again: the texture environment draws.
    ResetCombiners();
    GLuint texture = QuadrantTexture();
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    Quad(180.0f, 300.0f, 32.0f);
    CheckPixel("combiners off: the texture environment", 188, 308, 255, 0, 0);
    glDeleteTextures(1, &texture);
    CheckError("no errors", GL_NO_ERROR);
}

// Dot3 bump mapping: a normal map dotted with a light vector in the primary colour, times a base texture.
// Switching the register combiners off and on between draws: each draw takes the set-up of its mode, a set-up sent
// again after the switch has the constants and inputs changed while the other mode drew, and the texture environment
// changed while the combiners drew applies once they are off.
void TestSwitchingCombiners()
{
    BeginGroup("register combiners switched between draws");
    ResetState();
    glActiveTexture(GL_TEXTURE0);
    GLuint green = SolidTexture(0, 255, 0);
    glEnable(GL_TEXTURE_2D);
    SetConstant(GL_CONSTANT_COLOR0_NV, 1.0f, 0.0f, 0.0f);
    SumInto(GL_COMBINER0_NV, GL_RGB, GL_CONSTANT_COLOR0_NV, GL_UNSIGNED_IDENTITY_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV);
    OutputSpareZero(GL_RGB);
    glEnable(GL_REGISTER_COMBINERS_NV);
    Quad(20.0f, 300.0f, 32.0f);
    glDisable(GL_REGISTER_COMBINERS_NV);
    Quad(60.0f, 300.0f, 32.0f);
    glEnable(GL_REGISTER_COMBINERS_NV);
    Quad(100.0f, 300.0f, 32.0f);
    CheckPixel("combiners on: constant 0", 36, 316, 255, 0, 0);
    CheckPixel("combiners off: the texture environment", 76, 316, 0, 255, 0);
    CheckPixel("combiners on again: constant 0", 116, 316, 255, 0, 0);
    glDisable(GL_REGISTER_COMBINERS_NV);
    SetConstant(GL_CONSTANT_COLOR0_NV, 0.0f, 0.0f, 1.0f);
    Quad(140.0f, 300.0f, 32.0f);
    glEnable(GL_REGISTER_COMBINERS_NV);
    Quad(180.0f, 300.0f, 32.0f);
    CheckPixel("a constant changed while off", 196, 316, 0, 0, 255);
    glDisable(GL_REGISTER_COMBINERS_NV);
    SetConstant(GL_CONSTANT_COLOR1_NV, 1.0f, 0.0f, 1.0f);
    SumInto(GL_COMBINER0_NV, GL_RGB, GL_CONSTANT_COLOR1_NV, GL_UNSIGNED_IDENTITY_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV);
    Quad(220.0f, 300.0f, 32.0f);
    glEnable(GL_REGISTER_COMBINERS_NV);
    Quad(260.0f, 300.0f, 32.0f);
    CheckPixel("an input changed while off", 276, 316, 255, 0, 255);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_ADD);
    glDisable(GL_REGISTER_COMBINERS_NV);
    glColor3f(1.0f, 0.0f, 0.0f);
    Quad(300.0f, 300.0f, 32.0f);
    glColor3f(1.0f, 1.0f, 1.0f);
    CheckPixel("a texture environment changed while on", 316, 316, 255, 255, 0);
    glDeleteTextures(1, &green);
}

void TestDot3BumpMapping()
{
    BeginGroup("dot3 bump mapping (T3.4)");
    ResetState();
    // Normals: the left half (0, 0, 1), the right half (1, 0, 0).
    std::vector<uint8_t> normals(8 * 8 * 4);
    for (int texel = 0; texel < 64; texel++) {
        bool right = texel % 8 >= 4;
        const uint8_t encoded[4] = {static_cast<uint8_t>(right ? 255 : 128), 128, static_cast<uint8_t>(right ? 128 : 255), 255};
        std::memcpy(&normals[static_cast<size_t>(texel) * 4], encoded, 4);
    }
    glActiveTexture(GL_TEXTURE0);
    GLuint normalMap = NewTexture(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, normals.data());
    glEnable(GL_TEXTURE_2D);
    glActiveTexture(GL_TEXTURE1);
    GLuint base = SolidTexture(200, 100, 50);
    glEnable(GL_TEXTURE_2D);
    glEnable(GL_REGISTER_COMBINERS_NV);
    glCombinerParameteriNV(GL_NUM_GENERAL_COMBINERS_NV, 2);
    // Stage 0: spare 0 = expand(normal) . expand(light); stage 1: spare 0 x base.
    Input(GL_COMBINER0_NV, GL_RGB, GL_VARIABLE_A_NV, GL_TEXTURE0_ARB, GL_EXPAND_NORMAL_NV);
    Input(GL_COMBINER0_NV, GL_RGB, GL_VARIABLE_B_NV, GL_PRIMARY_COLOR_NV, GL_EXPAND_NORMAL_NV);
    glCombinerOutputNV(GL_COMBINER0_NV, GL_RGB, GL_SPARE0_NV, GL_DISCARD_NV, GL_DISCARD_NV, GL_NONE, GL_NONE, GL_TRUE, GL_FALSE, GL_FALSE);
    Input(GL_COMBINER1_NV, GL_RGB, GL_VARIABLE_A_NV, GL_SPARE0_NV);
    Input(GL_COMBINER1_NV, GL_RGB, GL_VARIABLE_B_NV, GL_TEXTURE1_ARB);
    glCombinerOutputNV(GL_COMBINER1_NV, GL_RGB, GL_DISCARD_NV, GL_DISCARD_NV, GL_SPARE0_NV, GL_NONE, GL_NONE, GL_FALSE, GL_FALSE, GL_FALSE);
    // The light along +z.
    glColor3f(0.5f, 0.5f, 1.0f);
    Quad(20.0f, 200.0f, 64.0f);
    CheckPixel("lit half: normal along the light", 36, 232, 200, 100, 50, 6);
    CheckPixel("dark half: normal across the light", 68, 232, 0, 0, 0, 6);
    // The light along +x lights the other half.
    glColor3f(1.0f, 0.5f, 0.5f);
    Quad(100.0f, 200.0f, 64.0f);
    CheckPixel("light along x: left half dark", 116, 232, 0, 0, 0, 6);
    CheckPixel("light along x: right half lit", 148, 232, 200, 100, 50, 6);
    glDeleteTextures(1, &normalMap);
    glDeleteTextures(1, &base);
}

// Specular per pixel: (N . H)^4 by squaring twice in the general combiners.
void TestPerPixelSpecular()
{
    BeginGroup("per-pixel specular (T3.4)");
    ResetState();
    // N = (0, 0.6, 0.8): N . H = 0.8 for H along +z, so (N . H)^4 = 0.41.
    glActiveTexture(GL_TEXTURE0);
    GLuint normalMap = SolidTexture(128, 204, 230);
    glEnable(GL_TEXTURE_2D);
    glEnable(GL_REGISTER_COMBINERS_NV);
    glCombinerParameteriNV(GL_NUM_GENERAL_COMBINERS_NV, 3);
    Input(GL_COMBINER0_NV, GL_RGB, GL_VARIABLE_A_NV, GL_TEXTURE0_ARB, GL_EXPAND_NORMAL_NV);
    Input(GL_COMBINER0_NV, GL_RGB, GL_VARIABLE_B_NV, GL_PRIMARY_COLOR_NV, GL_EXPAND_NORMAL_NV);
    glCombinerOutputNV(GL_COMBINER0_NV, GL_RGB, GL_SPARE0_NV, GL_DISCARD_NV, GL_DISCARD_NV, GL_NONE, GL_NONE, GL_TRUE, GL_FALSE, GL_FALSE);
    for (GLenum stage : {GL_COMBINER1_NV, GL_COMBINER2_NV}) {
        Input(stage, GL_RGB, GL_VARIABLE_A_NV, GL_SPARE0_NV);
        Input(stage, GL_RGB, GL_VARIABLE_B_NV, GL_SPARE0_NV);
        glCombinerOutputNV(stage, GL_RGB, GL_DISCARD_NV, GL_DISCARD_NV, GL_SPARE0_NV, GL_NONE, GL_NONE, GL_FALSE, GL_FALSE, GL_FALSE);
    }
    glColor3f(0.5f, 0.5f, 1.0f);
    Quad(20.0f, 200.0f, 32.0f);
    CheckPixel("(N . H)^4 at N . H = 0.8", 36, 216, 108, 108, 108, 8);
    // The highlight's colour from constant 0 in the final combiner: A = spare 0, B = constant 0.
    SetConstant(GL_CONSTANT_COLOR0_NV, 1.0f, 0.5f, 0.0f);
    glFinalCombinerInputNV(GL_VARIABLE_A_NV, GL_SPARE0_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glFinalCombinerInputNV(GL_VARIABLE_B_NV, GL_CONSTANT_COLOR0_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glFinalCombinerInputNV(GL_VARIABLE_C_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    Quad(60.0f, 200.0f, 32.0f);
    CheckPixel("highlight coloured by the final combiner's constant", 76, 216, 108, 54, 0, 8);
    glDeleteTextures(1, &normalMap);
}

// Fog through the final combiner: the initial final combiner is GL's fog, and other inputs take the fog factor too.
void TestFinalCombinerFog()
{
    BeginGroup("fog through the final combiner (T3.4)");
    ResetState();
    static const GLfloat FOG_COLOR[4] = {1.0f, 0.0f, 0.0f, 1.0f};
    glFogi(GL_FOG_MODE, GL_LINEAR);
    glFogf(GL_FOG_START, 0.0f);
    glFogf(GL_FOG_END, 1.0f);
    glFogfv(GL_FOG_COLOR, FOG_COLOR);
    glEnable(GL_FOG);
    glEnable(GL_REGISTER_COMBINERS_NV);
    glColor3f(0.0f, 0.0f, 1.0f);
    // At eye depth 0.5 the linear fog factor is 1/2.
    Quad(20.0f, 120.0f, 32.0f, SpreadCoordinates(), -0.5f);
    CheckPixel("initial final combiner fogs the colour", 36, 136, 128, 0, 128, 8);
    // A = 1 - fog factor swaps the two.
    glFinalCombinerInputNV(GL_VARIABLE_A_NV, GL_FOG, GL_UNSIGNED_INVERT_NV, GL_ALPHA);
    Quad(60.0f, 120.0f, 32.0f, SpreadCoordinates(), -0.25f);
    // Fog factor 3/4: (1 - 0.75) x blue + 0.75 x red.
    CheckPixel("inverted fog factor", 76, 136, 191, 0, 64, 8);
    // GL_FOG off: the fog register's alpha is 1, its colour the fog colour.
    glFinalCombinerInputNV(GL_VARIABLE_A_NV, GL_FOG, GL_UNSIGNED_IDENTITY_NV, GL_ALPHA);
    glDisable(GL_FOG);
    Quad(100.0f, 120.0f, 32.0f, SpreadCoordinates(), -0.5f);
    CheckPixel("fog off: the colour unfogged", 116, 136, 0, 0, 255, 6);
    glFinalCombinerInputNV(GL_VARIABLE_D_NV, GL_FOG, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    Quad(140.0f, 120.0f, 32.0f);
    CheckPixel("fog off: the fog colour as a register", 156, 136, 255, 0, 255, 6);
    // Fixed function again: the fixed function's own fog.
    ResetCombiners();
    glEnable(GL_FOG);
    Quad(180.0f, 120.0f, 32.0f, SpreadCoordinates(), -0.5f);
    CheckPixel("combiners off: fixed-function fog", 196, 136, 128, 0, 128, 8);
    glDisable(GL_FOG);
}

// Signed textures in the combiners: SIGNED_IDENTITY reads them as they are.
void TestSignedTextures()
{
    BeginGroup("signed textures");
    ResetState();
    glActiveTexture(GL_TEXTURE0);
    GLuint texture = SignedTexture(GL_SIGNED_RGB8_NV, GL_RGB, {-64, 64, 0});
    glEnable(GL_TEXTURE_2D);
    glEnable(GL_REGISTER_COMBINERS_NV);
    SumInto(GL_COMBINER0_NV, GL_RGB, GL_TEXTURE0_ARB, GL_SIGNED_IDENTITY_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV);
    Quad(20.0f, 60.0f, 32.0f);
    CheckPixelXemuGap("signed identity: -1/2 clamps to 0, 1/2 stays", 36, 76, 0, 128, 0, "ignores the filter's signed flags");
    SumInto(GL_COMBINER0_NV, GL_RGB, GL_TEXTURE0_ARB, GL_SIGNED_NEGATE_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV);
    Quad(60.0f, 60.0f, 32.0f);
    CheckPixelXemuGap("signed negate: 1/2 and -1/2", 76, 76, 128, 0, 0, "ignores the filter's signed flags");
    GLint size = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_GREEN_SIZE, &size);
    CheckInteger("signed RGB8 has 8 green bits", size, 8);
    glDeleteTextures(1, &texture);
    // Texture offset and HILO textures take their own pixel formats.
    GLuint offsets = NewTexture(GL_TEXTURE_2D);
    const int8_t TEXEL[4] = {0, 0, 0, 0};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DSDT8_NV, 1, 1, 0, GL_RGBA, GL_BYTE, TEXEL);
    CheckError("DSDT texture from RGBA pixels: GL_INVALID_OPERATION", GL_INVALID_OPERATION);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_DSDT_NV, GL_BYTE, TEXEL);
    CheckError("RGBA texture from DSDT pixels: GL_INVALID_OPERATION", GL_INVALID_OPERATION);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_HILO16_NV, 1, 1, 0, GL_HILO_NV, GL_SHORT, TEXEL);
    CheckError("HILO texture from HILO pixels", GL_NO_ERROR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DSDT8_MAG8_INTENSITY8_NV, 1, 1, 0, GL_DSDT_MAG_VIB_NV, GL_BYTE, TEXEL);
    CheckError("DSDT magnitude intensity texture from DSDT_MAG_VIB pixels", GL_NO_ERROR);
    glDeleteTextures(1, &offsets);
}

// --- Texture shaders: state, consistency and errors

GLint Consistent()
{
    GLint consistent = -1;
    glGetTexEnviv(GL_TEXTURE_SHADER_NV, GL_SHADER_CONSISTENT_NV, &consistent);
    return consistent;
}

void TestTextureShaderState()
{
    BeginGroup("texture shader state");
    ResetState();
    Report(glIsEnabled(GL_TEXTURE_SHADER_NV) == GL_FALSE, "GL_TEXTURE_SHADER_NV starts off");
    GLint value = 0;
    glActiveTexture(GL_TEXTURE2);
    glGetTexEnviv(GL_TEXTURE_SHADER_NV, GL_SHADER_OPERATION_NV, &value);
    CheckInteger("operation starts as GL_NONE", value, GL_NONE);
    GLint modes[4] = {};
    glGetTexEnviv(GL_TEXTURE_SHADER_NV, GL_CULL_MODES_NV, modes);
    CheckInteger("cull modes start as GL_GEQUAL", modes[3], GL_GEQUAL);
    GLfloat eye[3] = {};
    glGetTexEnvfv(GL_TEXTURE_SHADER_NV, GL_CONST_EYE_NV, eye);
    CheckFloat("constant eye starts at (0, 0, -1)", eye[2], -1.0f);
    CheckInteger("GL_NONE is consistent", Consistent(), 1);

    glActiveTexture(GL_TEXTURE0);
    glTexEnvi(GL_TEXTURE_SHADER_NV, GL_SHADER_OPERATION_NV, GL_DOT_PRODUCT_NV);
    CheckError("dot product on unit 0: GL_INVALID_OPERATION", GL_INVALID_OPERATION);
    glActiveTexture(GL_TEXTURE1);
    glTexEnvi(GL_TEXTURE_SHADER_NV, GL_SHADER_OPERATION_NV, GL_DOT_PRODUCT_TEXTURE_2D_NV);
    CheckError("dot product texture 2D on unit 1: GL_INVALID_OPERATION", GL_INVALID_OPERATION);
    glTexEnvi(GL_TEXTURE_SHADER_NV, GL_PREVIOUS_TEXTURE_INPUT_NV, GL_TEXTURE1);
    CheckError("unit 1 reading itself: GL_INVALID_OPERATION", GL_INVALID_OPERATION);
    glActiveTexture(GL_TEXTURE3);
    glTexEnvi(GL_TEXTURE_SHADER_NV, GL_SHADER_OPERATION_NV, GL_DOT_PRODUCT_NV);
    CheckError("dot product on the last unit: GL_INVALID_OPERATION", GL_INVALID_OPERATION);
    glTexEnvi(GL_TEXTURE_SHADER_NV, GL_SHADER_OPERATION_NV, GL_REPLACE);
    CheckError("a texture function as an operation: GL_INVALID_ENUM", GL_INVALID_ENUM);

    // Consistency follows the textures and the stages before.
    glActiveTexture(GL_TEXTURE0);
    glTexEnvi(GL_TEXTURE_SHADER_NV, GL_SHADER_OPERATION_NV, GL_TEXTURE_2D);
    CheckInteger("TEXTURE_2D without a texture is not consistent", Consistent(), 0);
    GLuint colors = SolidTexture(255, 255, 255);
    CheckInteger("TEXTURE_2D with a texture is consistent", Consistent(), 1);
    glActiveTexture(GL_TEXTURE1);
    QuadrantTexture();
    glTexEnvi(GL_TEXTURE_SHADER_NV, GL_SHADER_OPERATION_NV, GL_OFFSET_TEXTURE_2D_NV);
    CheckInteger("offset texture reading colours is not consistent", Consistent(), 0);
    glActiveTexture(GL_TEXTURE0);
    GLuint offsets = SignedTexture(GL_DSDT8_NV, GL_DSDT_NV, {0, 0});
    glActiveTexture(GL_TEXTURE1);
    CheckInteger("offset texture reading DSDT is consistent", Consistent(), 1);
    glTexEnvi(GL_TEXTURE_SHADER_NV, GL_SHADER_OPERATION_NV, GL_DEPENDENT_GB_TEXTURE_2D_NV);
    CheckInteger("dependent read of DSDT is not consistent", Consistent(), 0);
    glActiveTexture(GL_TEXTURE2);
    glTexEnvi(GL_TEXTURE_SHADER_NV, GL_SHADER_OPERATION_NV, GL_DOT_PRODUCT_DEPTH_REPLACE_NV);
    CheckInteger("depth replace without a dot product before it is not consistent", Consistent(), 0);
    glDeleteTextures(1, &colors);
    glDeleteTextures(1, &offsets);
    CheckError("no errors", GL_NO_ERROR);
}

// --- Texture shaders: scenes (T3.5)

// Sets the active unit's shader operation and texture function.
void Operation(int unit, GLenum operation, GLenum function = GL_NONE)
{
    glActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(unit));
    glTexEnvi(GL_TEXTURE_SHADER_NV, GL_SHADER_OPERATION_NV, static_cast<GLint>(operation));
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, static_cast<GLint>(function));
}

void TestTextureShaderBasics()
{
    BeginGroup("texture shader stages");
    ResetState();
    glEnable(GL_TEXTURE_SHADER_NV);
    // TEXTURE_2D samples whatever the enables say.
    glActiveTexture(GL_TEXTURE0);
    GLuint quadrants = QuadrantTexture();
    Operation(0, GL_TEXTURE_2D, GL_REPLACE);
    Quad(20.0f, 400.0f, 32.0f);
    CheckPixel("TEXTURE_2D with GL_TEXTURE_2D disabled", 26, 406, 255, 0, 0);
    CheckPixel("TEXTURE_2D: its top right", 46, 426, 255, 255, 255);
    // PASS_THROUGH: the coordinates as the colour.
    Operation(0, GL_PASS_THROUGH_NV, GL_REPLACE);
    QuadCoordinates coordinates = SpreadCoordinates();
    SetCoordinates(coordinates, 0, 0.25f, 0.5f, 0.75f, 1.0f);
    Quad(60.0f, 400.0f, 32.0f, coordinates);
    CheckPixel("PASS_THROUGH gives (s, t, r)", 76, 416, 64, 128, 191);
    // CULL_FRAGMENT: s runs -1 to 1; GEQUAL keeps s >= 0, LESS keeps s < 0.
    Operation(0, GL_CULL_FRAGMENT_NV);
    QuadCoordinates spread = SpreadCoordinates();
    for (int corner = 0; corner < 4; corner++)
        spread.units[0][corner][0] = spread.units[0][corner][0] * 2.0f - 1.0f;
    Quad(100.0f, 400.0f, 32.0f, spread);
    CheckPixel("cull GEQUAL: s < 0 culled", 106, 416, 0, 0, 0);
    CheckPixel("cull GEQUAL: s >= 0 drawn", 126, 416, 255, 255, 255);
    static const GLint LESS_ON_S[4] = {GL_LESS, GL_GEQUAL, GL_GEQUAL, GL_GEQUAL};
    glTexEnviv(GL_TEXTURE_SHADER_NV, GL_CULL_MODES_NV, LESS_ON_S);
    Quad(140.0f, 400.0f, 32.0f, spread);
    CheckPixel("cull LESS: s < 0 drawn", 146, 416, 255, 255, 255);
    CheckPixel("cull LESS: s >= 0 culled", 166, 416, 0, 0, 0);
    // A clip plane takes a stage the texture shader leaves at NONE.
    Operation(0, GL_TEXTURE_2D, GL_REPLACE);
    const GLdouble rightOf200[4] = {1.0, 0.0, 0.0, -200.0};
    glClipPlane(GL_CLIP_PLANE0, rightOf200);
    glEnable(GL_CLIP_PLANE0);
    Quad(184.0f, 400.0f, 32.0f);
    glDisable(GL_CLIP_PLANE0);
    CheckPixel("clip plane beside the texture shader: clipped", 192, 406, 0, 0, 0);
    CheckPixel("clip plane beside the texture shader: drawn", 208, 406, 0, 255, 0);
    // Off: conventional texturing again (the texture is not enabled).
    glDisable(GL_TEXTURE_SHADER_NV);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glColor3f(0.0f, 0.0f, 1.0f);
    Quad(230.0f, 400.0f, 32.0f);
    CheckPixel("texture shader off: the enables again", 246, 416, 0, 0, 255);
    glDeleteTextures(1, &quadrants);
}

// Dependent reads: stage 1 samples at stage 0's (green, blue) or (alpha, red).
void TestDependentReads()
{
    BeginGroup("dependent reads (T3.5)");
    ResetState();
    glEnable(GL_TEXTURE_SHADER_NV);
    glActiveTexture(GL_TEXTURE1);
    GLuint quadrants = QuadrantTexture();
    glActiveTexture(GL_TEXTURE0);
    GLuint coordinates = SolidTexture(191, 191, 64, 64);
    Operation(0, GL_TEXTURE_2D);
    Operation(1, GL_DEPENDENT_GB_TEXTURE_2D_NV, GL_REPLACE);
    Quad(20.0f, 300.0f, 32.0f);
    // (green, blue) = (0.75, 0.25): the bottom right quadrant.
    CheckPixel("DEPENDENT_GB reads at (0.75, 0.25)", 36, 316, 0, 255, 0);
    Operation(1, GL_DEPENDENT_AR_TEXTURE_2D_NV, GL_REPLACE);
    Quad(60.0f, 300.0f, 32.0f);
    // (alpha, red) = (0.25, 0.75): the top left quadrant.
    CheckPixel("DEPENDENT_AR reads at (0.25, 0.75)", 76, 316, 0, 0, 255);
    glDeleteTextures(1, &quadrants);
    glDeleteTextures(1, &coordinates);
}

// Environment-mapped bump mapping: stage 1's coordinates offset by stage 0's (ds, dt) through the offset matrix.
void TestOffsetTextures()
{
    BeginGroup("offset textures, bump environment mapping (T3.5)");
    ResetState();
    glEnable(GL_TEXTURE_SHADER_NV);
    glActiveTexture(GL_TEXTURE1);
    GLuint quadrants = QuadrantTexture();
    glActiveTexture(GL_TEXTURE0);
    GLuint offsets = SignedTexture(GL_DSDT8_NV, GL_DSDT_NV, {64, 0});
    Operation(0, GL_TEXTURE_2D);
    Operation(1, GL_OFFSET_TEXTURE_2D_NV, GL_REPLACE);
    QuadCoordinates coordinates = SpreadCoordinates();
    SetCoordinates(coordinates, 1, 0.25f, 0.25f, 0.0f, 1.0f);
    Quad(20.0f, 200.0f, 32.0f, coordinates);
    CheckPixel("ds 1/2 moves s from 1/4 to 3/4", 36, 216, 0, 255, 0);
    static const GLfloat NO_OFFSET[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    glTexEnvfv(GL_TEXTURE_SHADER_NV, GL_OFFSET_TEXTURE_MATRIX_NV, NO_OFFSET);
    Quad(60.0f, 200.0f, 32.0f, coordinates);
    CheckPixel("a zero matrix keeps s at 1/4", 76, 216, 255, 0, 0);
    // The matrix's second row: dt = a2 ds, so t moves up instead.
    static const GLfloat ROTATED[4] = {0.0f, 1.0f, 1.0f, 0.0f};
    glTexEnvfv(GL_TEXTURE_SHADER_NV, GL_OFFSET_TEXTURE_MATRIX_NV, ROTATED);
    Quad(100.0f, 200.0f, 32.0f, coordinates);
    CheckPixel("a rotating matrix moves t instead", 116, 216, 0, 0, 255);
    // A negative ds moves s back.
    static const GLfloat IDENTITY[4] = {1.0f, 0.0f, 0.0f, 1.0f};
    glTexEnvfv(GL_TEXTURE_SHADER_NV, GL_OFFSET_TEXTURE_MATRIX_NV, IDENTITY);
    glActiveTexture(GL_TEXTURE0);
    GLuint negative = SignedTexture(GL_DSDT8_NV, GL_DSDT_NV, {-64, 0});
    SetCoordinates(coordinates, 1, 0.75f, 0.25f, 0.0f, 1.0f);
    Quad(140.0f, 200.0f, 32.0f, coordinates);
    CheckPixel("ds -1/2 moves s from 3/4 to 1/4", 156, 216, 255, 0, 0);
    // OFFSET_TEXTURE_2D_SCALE: the colour times scale x magnitude + bias.
    GLuint magnitudes = SignedTexture(GL_DSDT8_MAG8_NV, GL_DSDT_MAG_NV, {64, 0, 63});
    Operation(1, GL_OFFSET_TEXTURE_2D_SCALE_NV, GL_REPLACE);
    SetCoordinates(coordinates, 1, 0.25f, 0.25f, 0.0f, 1.0f);
    Quad(180.0f, 200.0f, 32.0f, coordinates);
    CheckPixel("scaled by its magnitude 1/2", 196, 216, 0, 127, 0, 8);
    glTexEnvf(GL_TEXTURE_SHADER_NV, GL_OFFSET_TEXTURE_BIAS_NV, 0.25f);
    Quad(220.0f, 200.0f, 32.0f, coordinates);
    CheckPixel("magnitude 1/2 plus bias 1/4", 236, 216, 0, 191, 0, 8);
    glDeleteTextures(1, &quadrants);
    glDeleteTextures(1, &offsets);
    glDeleteTextures(1, &negative);
    glDeleteTextures(1, &magnitudes);
}

// Dot products: stage 0's normal dotted with each stage's (s, t, r), then a 2D or cube map read at the products.
void TestDotProducts()
{
    BeginGroup("dot products and cube reflection (T3.5)");
    ResetState();
    glEnable(GL_TEXTURE_SHADER_NV);
    glActiveTexture(GL_TEXTURE2);
    GLuint quadrants = QuadrantTexture();
    glActiveTexture(GL_TEXTURE0);
    GLuint alongX = SolidTexture(255, 128, 128);
    Operation(0, GL_TEXTURE_2D);
    Operation(1, GL_DOT_PRODUCT_NV);
    glTexEnvi(GL_TEXTURE_SHADER_NV, GL_RGBA_UNSIGNED_DOT_PRODUCT_MAPPING_NV, GL_EXPAND_NORMAL_NV);
    Operation(2, GL_DOT_PRODUCT_TEXTURE_2D_NV, GL_REPLACE);
    glTexEnvi(GL_TEXTURE_SHADER_NV, GL_RGBA_UNSIGNED_DOT_PRODUCT_MAPPING_NV, GL_EXPAND_NORMAL_NV);
    QuadCoordinates coordinates = SpreadCoordinates();
    SetCoordinates(coordinates, 1, 0.25f, 0.0f, 0.0f, 1.0f);
    SetCoordinates(coordinates, 2, 0.75f, 0.0f, 0.0f, 1.0f);
    Quad(20.0f, 100.0f, 32.0f, coordinates);
    CheckPixel("DOT_PRODUCT_TEXTURE_2D reads at (0.25, 0.75)", 36, 116, 0, 0, 255);
    glActiveTexture(GL_TEXTURE2);
    CheckInteger("DOT_PRODUCT_TEXTURE_2D after a dot product is consistent", Consistent(), 1);

    // Three dot products into a cube map: the rows of the identity give the normal itself.
    ResetState();
    glEnable(GL_TEXTURE_SHADER_NV);
    glActiveTexture(GL_TEXTURE3);
    GLuint cube = FaceCubeMap();
    glActiveTexture(GL_TEXTURE0);
    GLuint alongZ = SolidTexture(128, 128, 255);
    Operation(0, GL_TEXTURE_2D);
    for (int unit = 1; unit <= 3; unit++) {
        Operation(unit, unit < 3 ? GL_DOT_PRODUCT_NV : GL_DOT_PRODUCT_TEXTURE_CUBE_MAP_NV, unit < 3 ? GL_NONE : GL_REPLACE);
        glTexEnvi(GL_TEXTURE_SHADER_NV, GL_RGBA_UNSIGNED_DOT_PRODUCT_MAPPING_NV, GL_EXPAND_NORMAL_NV);
    }
    coordinates = SpreadCoordinates();
    SetCoordinates(coordinates, 1, 1.0f, 0.0f, 0.0f, 1.0f);
    SetCoordinates(coordinates, 2, 0.0f, 1.0f, 0.0f, 0.0f);
    SetCoordinates(coordinates, 3, 0.0f, 0.0f, 1.0f, 1.0f);
    Quad(60.0f, 100.0f, 32.0f, coordinates);
    CheckPixel("DOT_PRODUCT_TEXTURE_CUBE_MAP: normal +z", 76, 116, 0, 0, 255);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, alongX);
    Quad(100.0f, 100.0f, 32.0f, coordinates);
    CheckPixel("DOT_PRODUCT_TEXTURE_CUBE_MAP: normal +x", 116, 116, 255, 0, 0);
    // A signed normal map (two's complement, GL's mapping): +x again.
    GLuint signedNormal = SignedTexture(GL_SIGNED_RGB8_NV, GL_RGB, {127, 0, 0});
    Quad(140.0f, 100.0f, 32.0f, coordinates);
    CheckPixel("signed normal map: normal +x", 156, 116, 255, 0, 0);

    // The reflection of the eye vector (the q coordinates) about the normal: E = (1, 0, 0.2) about +z is (-1, 0, 0.2).
    glBindTexture(GL_TEXTURE_2D, alongZ);
    Operation(3, GL_DOT_PRODUCT_REFLECT_CUBE_MAP_NV, GL_REPLACE);
    SetCoordinates(coordinates, 1, 1.0f, 0.0f, 0.0f, 1.0f);
    SetCoordinates(coordinates, 2, 0.0f, 1.0f, 0.0f, 0.0f);
    SetCoordinates(coordinates, 3, 0.0f, 0.0f, 1.0f, 0.2f);
    Quad(180.0f, 100.0f, 32.0f, coordinates);
    CheckPixel("reflection of (1, 0, 0.2) about +z looks to -x", 196, 116, 0, 255, 255);
    SetCoordinates(coordinates, 1, 1.0f, 0.0f, 0.0f, 0.0f);
    SetCoordinates(coordinates, 3, 0.0f, 0.0f, 1.0f, 1.0f);
    Quad(220.0f, 100.0f, 32.0f, coordinates);
    CheckPixel("reflection of +z about +z looks to +z", 236, 116, 0, 0, 255);
    // The constant eye vector instead of the q coordinates.
    Operation(3, GL_DOT_PRODUCT_CONST_EYE_REFLECT_CUBE_MAP_NV, GL_REPLACE);
    static const GLfloat EYE[3] = {1.0f, 0.0f, 0.2f};
    glTexEnvfv(GL_TEXTURE_SHADER_NV, GL_CONST_EYE_NV, EYE);
    Quad(260.0f, 100.0f, 32.0f, coordinates);
    CheckPixelXemuGap("constant eye (1, 0, 0.2) about +z looks to -x", 276, 116, 0, 255, 255, "lacks the constant-eye reflection");
    CheckInteger("constant-eye reflection is consistent", Consistent(), 1);
    // The diffuse cube map on stage 2 reads at the three dot products (the normal), the reflection on stage 3 after it.
    Operation(3, GL_DOT_PRODUCT_REFLECT_CUBE_MAP_NV);
    glTexEnvi(GL_TEXTURE_SHADER_NV, GL_RGBA_UNSIGNED_DOT_PRODUCT_MAPPING_NV, GL_EXPAND_NORMAL_NV);
    Operation(2, GL_DOT_PRODUCT_DIFFUSE_CUBE_MAP_NV, GL_REPLACE);
    glTexEnvi(GL_TEXTURE_SHADER_NV, GL_RGBA_UNSIGNED_DOT_PRODUCT_MAPPING_NV, GL_EXPAND_NORMAL_NV);
    glBindTexture(GL_TEXTURE_CUBE_MAP, cube);
    CheckInteger("diffuse cube map before a reflection is consistent", Consistent(), 1);
    SetCoordinates(coordinates, 1, 1.0f, 0.0f, 0.0f, 1.0f);
    SetCoordinates(coordinates, 3, 0.0f, 0.0f, 1.0f, 0.2f);
    Quad(300.0f, 100.0f, 32.0f, coordinates);
    CheckPixel("diffuse cube map at the normal +z", 316, 116, 0, 0, 255);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_NONE);
    Operation(3, GL_DOT_PRODUCT_REFLECT_CUBE_MAP_NV, GL_REPLACE);
    Quad(340.0f, 100.0f, 32.0f, coordinates);
    CheckPixel("reflection after the diffuse cube map looks to -x", 356, 116, 0, 255, 255);
    Operation(3, GL_NONE);
    glActiveTexture(GL_TEXTURE2);
    CheckInteger("diffuse cube map without a reflection is not consistent", Consistent(), 0);

    // TEXTURE_1D: a 1D texture, as N x 1.
    ResetState();
    glEnable(GL_TEXTURE_SHADER_NV);
    glActiveTexture(GL_TEXTURE0);
    GLuint line = NewTexture(GL_TEXTURE_1D);
    const uint8_t LINE[2][4] = {{255, 0, 0, 255}, {0, 255, 0, 255}};
    glTexImage1D(GL_TEXTURE_1D, 0, GL_RGBA8, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, LINE);
    Operation(0, GL_TEXTURE_1D, GL_REPLACE);
    Quad(380.0f, 100.0f, 32.0f);
    CheckPixel("TEXTURE_1D: its left texel", 386, 116, 255, 0, 0);
    CheckPixel("TEXTURE_1D: its right texel", 406, 116, 0, 255, 0);
    glDeleteTextures(1, &line);
    glDeleteTextures(1, &quadrants);
    glDeleteTextures(1, &alongX);
    glDeleteTextures(1, &alongZ);
    glDeleteTextures(1, &signedNormal);
    glDeleteTextures(1, &cube);
    CheckError("no errors", GL_NO_ERROR);
}

// --- Milestone 2's leftovers

void TestFixedPointAliases()
{
    BeginGroup("OpenGL ES fixed-point aliases");
    ResetState();
    constexpr GLfixed ONE = 0x10000;
    const GLfixed diffuse[4] = {ONE / 2, ONE / 4, ONE, ONE};
    glLightxv(GL_LIGHT2, GL_DIFFUSE, diffuse);
    GLfixed fixedValues[4] = {};
    glGetLightxv(GL_LIGHT2, GL_DIFFUSE, fixedValues);
    CheckInteger("glLightxv and glGetLightxv", fixedValues[1], ONE / 4);
    glLightx(GL_LIGHT2, GL_SPOT_EXPONENT, 8 * ONE);
    GLfloat value = 0.0f;
    glGetLightfv(GL_LIGHT2, GL_SPOT_EXPONENT, &value);
    CheckFloat("glLightx", value, 8.0f);
    const GLfixed emission[4] = {ONE / 2, 0, 0, ONE};
    glMaterialxv(GL_FRONT_AND_BACK, GL_EMISSION, emission);
    glGetMaterialxv(GL_FRONT, GL_EMISSION, fixedValues);
    CheckInteger("glMaterialxv and glGetMaterialxv", fixedValues[0], ONE / 2);
    glMaterialx(GL_FRONT_AND_BACK, GL_SHININESS, 16 * ONE);
    glGetMaterialfv(GL_FRONT, GL_SHININESS, &value);
    CheckFloat("glMaterialx", value, 16.0f);
    const GLfixed ambient[4] = {ONE / 4, ONE / 4, ONE / 4, ONE};
    glLightModelxv(GL_LIGHT_MODEL_AMBIENT, ambient);
    GLfloat floats[4] = {};
    glGetFloatv(GL_LIGHT_MODEL_AMBIENT, floats);
    CheckFloat("glLightModelxv", floats[0], 0.25f);
    glLightModelx(GL_LIGHT_MODEL_TWO_SIDE, ONE);
    GLboolean twoSided = GL_FALSE;
    glGetBooleanv(GL_LIGHT_MODEL_TWO_SIDE, &twoSided);
    Report(twoSided == GL_TRUE, "glLightModelx");
    glLightModelx(GL_LIGHT_MODEL_TWO_SIDE, 0);
    glFogx(GL_FOG_MODE, GL_EXP2);
    GLint mode = 0;
    glGetIntegerv(GL_FOG_MODE, &mode);
    CheckInteger("glFogx takes the mode as an enumerant", mode, GL_EXP2);
    glFogx(GL_FOG_DENSITY, ONE / 2);
    glGetFloatv(GL_FOG_DENSITY, &value);
    CheckFloat("glFogx density", value, 0.5f);
    const GLfixed fogColor[4] = {ONE, ONE / 2, 0, ONE};
    glFogxv(GL_FOG_COLOR, fogColor);
    glGetFloatv(GL_FOG_COLOR, floats);
    CheckFloat("glFogxv colour", floats[1], 0.5f);
    glPointSizex(3 * ONE);
    glGetFloatv(GL_POINT_SIZE, &value);
    CheckFloat("glPointSizex", value, 3.0f);
    glPointParameterx(GL_POINT_SIZE_MIN, 2 * ONE);
    glGetFloatv(GL_POINT_SIZE_MIN, &value);
    CheckFloat("glPointParameterx", value, 2.0f);
    const GLfixed attenuation[3] = {ONE, ONE / 2, 0};
    glPointParameterxv(GL_POINT_DISTANCE_ATTENUATION, attenuation);
    glGetFloatv(GL_POINT_DISTANCE_ATTENUATION, floats);
    CheckFloat("glPointParameterxv", floats[1], 0.5f);
    glLineWidthx(2 * ONE);
    glGetFloatv(GL_LINE_WIDTH, &value);
    CheckFloat("glLineWidthx", value, 2.0f);
    glPolygonOffsetx(ONE, 2 * ONE);
    glGetFloatv(GL_POLYGON_OFFSET_UNITS, &value);
    CheckFloat("glPolygonOffsetx", value, 2.0f);
    glAlphaFuncx(GL_GREATER, ONE / 2);
    glGetFloatv(GL_ALPHA_TEST_REF, &value);
    CheckFloat("glAlphaFuncx", value, 0.5f);
    const GLfloat plane[4] = {1.0f, 2.0f, 3.0f, 4.0f};
    glClipPlanef(GL_CLIP_PLANE1, plane);
    GLfloat planeBack[4] = {};
    glGetClipPlanef(GL_CLIP_PLANE1, planeBack);
    CheckFloat("glClipPlanef and glGetClipPlanef", planeBack[2], 3.0f);
    const GLfixed fixedPlane[4] = {ONE, 0, 0, -ONE};
    glClipPlanex(GL_CLIP_PLANE1, fixedPlane);
    glGetClipPlanex(GL_CLIP_PLANE1, fixedValues);
    CheckInteger("glClipPlanex and glGetClipPlanex", fixedValues[3], -ONE);
    glPointSize(1.0f);
    glPointParameterf(GL_POINT_SIZE_MIN, 0.0f);
    const GLfloat noAttenuation[3] = {1.0f, 0.0f, 0.0f};
    glPointParameterfv(GL_POINT_DISTANCE_ATTENUATION, noAttenuation);
    glLineWidth(1.0f);
    glPolygonOffset(0.0f, 0.0f);
    CheckError("no errors", GL_NO_ERROR);
}

// A point sprite textured on unit 0: the NV2A replaces stage 3's coordinates, so unit 0 moves there for the draw.
void TestPointSpriteOnUnitZero()
{
    BeginGroup("point sprites on unit 0");
    ResetState();
    const char *extensions = reinterpret_cast<const char *>(glGetString(GL_EXTENSIONS));
    for (const char *name : {"GL_ARB_point_sprite", "GL_ARB_point_parameters"}) {
        char check[64];
        std::snprintf(check, sizeof(check), "GL_EXTENSIONS lists %s", name);
        Report(extensions != nullptr && std::strstr(extensions, name) != nullptr, check);
    }
    glActiveTexture(GL_TEXTURE0);
    GLuint quadrants = QuadrantTexture();
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glTexEnvi(GL_POINT_SPRITE, GL_COORD_REPLACE, GL_TRUE);
    glEnable(GL_POINT_SPRITE);
    glPointSize(32.0f);
    glBegin(GL_POINTS);
    glTexCoord2f(0.9f, 0.9f);
    glVertex2f(320.0f, 240.0f);
    glEnd();
    // s runs left to right (the left quadrants have no green, the right ones full green), t from the top down
    // (ARB_point_sprite).
    CheckPixel("sprite on unit 0: s near its left", 310, 236, -1, 0, -1);
    CheckPixel("sprite on unit 0: s near its right", 330, 236, -1, 255, -1);
    CheckPixelXemuGap("sprite on unit 0: top left", 310, 250, 255, 0, 0, "runs t upwards");
    CheckPixelXemuGap("sprite on unit 0: top right", 330, 250, 0, 255, 0, "runs t upwards");
    CheckPixelXemuGap("sprite on unit 0: bottom left", 310, 230, 0, 0, 255, "runs t upwards");
    CheckPixelXemuGap("sprite on unit 0: bottom right", 330, 230, 255, 255, 255, "runs t upwards");
    // A triangle after it samples at its own coordinates on unit 0 again.
    glDisable(GL_POINT_SPRITE);
    QuadCoordinates coordinates = SpreadCoordinates();
    SetCoordinates(coordinates, 0, 0.9f, 0.9f, 0.0f, 1.0f);
    Quad(400.0f, 220.0f, 32.0f, coordinates);
    CheckPixel("a quad after the sprite: unit 0's own coordinates", 416, 236, 255, 255, 255);
    glTexEnvi(GL_POINT_SPRITE, GL_COORD_REPLACE, GL_FALSE);
    glPointSize(1.0f);
    glDeleteTextures(1, &quadrants);
}

// GL_TEXTURE_MIN_LOD and GL_TEXTURE_MAX_LOD: a 64 x 64 texture whose levels are red, green, blue, ... drawn at 64
// pixels (level 0) and at 8 (level 3).
void TestLevelOfDetailClamps()
{
    BeginGroup("texture level-of-detail clamps");
    ResetState();
    constexpr uint8_t LEVEL_COLORS[7][3] = {{255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {255, 255, 0}, {255, 0, 255}, {0, 255, 255}, {255, 255, 255}};
    glActiveTexture(GL_TEXTURE0);
    GLuint texture = NewTexture(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
    for (int level = 0; level < 7; level++) {
        int side = 64 >> level;
        std::vector<uint8_t> image(static_cast<size_t>(side) * side * 4);
        for (int texel = 0; texel < side * side; texel++) {
            std::memcpy(&image[static_cast<size_t>(texel) * 4], LEVEL_COLORS[level], 3);
            image[static_cast<size_t>(texel) * 4 + 3] = 255;
        }
        glTexImage2D(GL_TEXTURE_2D, level, GL_RGBA8, side, side, 0, GL_RGBA, GL_UNSIGNED_BYTE, image.data());
    }
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    Quad(20.0f, 20.0f, 64.0f);
    Quad(100.0f, 20.0f, 8.0f);
    CheckPixel("no clamps: level 0 at 64 pixels", 52, 52, 255, 0, 0);
    CheckPixel("no clamps: level 3 at 8 pixels", 104, 24, 255, 255, 0);
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_LOD, 1.0f);
    Quad(140.0f, 20.0f, 64.0f);
    CheckPixelXemuGap("GL_TEXTURE_MIN_LOD 1: level 1 at 64 pixels", 172, 52, 0, 255, 0, "reads the clamps as whole levels");
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_LOD, -1000.0f);
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_LOD, 1.0f);
    Quad(220.0f, 20.0f, 8.0f);
    CheckPixelXemuGap("GL_TEXTURE_MAX_LOD 1: level 1 at 8 pixels", 224, 24, 0, 255, 0, "reads the clamps as whole levels");
    GLfloat value = 0.0f;
    glGetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_MAX_LOD, &value);
    CheckFloat("GL_TEXTURE_MAX_LOD read back", value, 1.0f);
    glDeleteTextures(1, &texture);
}

// --- The scene the title keeps showing

// A bump-mapped quad lit from a light circling it (dot3 in the register combiners).
void DrawShowcase(GLuint normalMap, float angle)
{
    ResetState();
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, normalMap);
    glEnable(GL_TEXTURE_2D);
    glEnable(GL_REGISTER_COMBINERS_NV);
    Input(GL_COMBINER0_NV, GL_RGB, GL_VARIABLE_A_NV, GL_TEXTURE0_ARB, GL_EXPAND_NORMAL_NV);
    Input(GL_COMBINER0_NV, GL_RGB, GL_VARIABLE_B_NV, GL_PRIMARY_COLOR_NV, GL_EXPAND_NORMAL_NV);
    glCombinerOutputNV(GL_COMBINER0_NV, GL_RGB, GL_SPARE0_NV, GL_DISCARD_NV, GL_DISCARD_NV, GL_NONE, GL_NONE, GL_TRUE, GL_FALSE, GL_FALSE);
    float x = 0.7f * std::cos(angle);
    float y = 0.7f * std::sin(angle);
    glColor3f(0.5f + 0.5f * x, 0.5f + 0.5f * y, 0.5f + 0.5f * 0.7f);
    QuadCoordinates coordinates = SpreadCoordinates();
    for (auto &corner : coordinates.units[0]) {
        corner[0] *= 4.0f;
        corner[1] *= 4.0f;
    }
    Quad(160.0f, 80.0f, 320.0f, coordinates);
    status::DrawOverFrame();
    gl::SwapBuffers();
}

// A normal map of round bumps, 64 x 64, repeating.
GLuint BumpNormalMap()
{
    std::vector<uint8_t> image(64 * 64 * 4);
    for (int y = 0; y < 64; y++) {
        for (int x = 0; x < 64; x++) {
            float dx = (static_cast<float>(x % 16) - 7.5f) / 8.0f;
            float dy = (static_cast<float>(y % 16) - 7.5f) / 8.0f;
            float z = std::sqrt(std::fmax(0.0f, 1.0f - dx * dx - dy * dy));
            float length = std::sqrt(dx * dx + dy * dy + z * z) + 1e-6f;
            uint8_t *texel = &image[static_cast<size_t>(y * 64 + x) * 4];
            texel[0] = static_cast<uint8_t>(std::lround((dx / length * 0.5f + 0.5f) * 255.0f));
            texel[1] = static_cast<uint8_t>(std::lround((dy / length * 0.5f + 0.5f) * 255.0f));
            texel[2] = static_cast<uint8_t>(std::lround((z / length * 0.5f + 0.5f) * 255.0f));
            texel[3] = 255;
        }
    }
    GLuint texture = NewTexture(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, image.data());
    return texture;
}

}  // namespace

int main()
{
    if (!video::SetMode(WIDTH, HEIGHT, 32, video::DEFAULT_REFRESH_HZ))
        return 1;
    gl::ContextAttributes attributes;
    attributes.alphaBits = 8;
    gl::ContextResult result = gl::ContextResult::SUCCESS;
    gl::Context *context = gl::CreateContext(attributes, &result);
    if (context == nullptr || !gl::MakeCurrent(context)) {
        std::printf("gl_combiners: no context: %s\n", gl::DescribeContextResult(result));
        return 1;
    }
    std::printf("gl_combiners: running\n");
    status::Start("gl_combiners", 16, status::Display::OVER_GPU);
    TestCombinerState();
    TestCombinerBasics();
    TestFullChain();
    TestKeptWirings();
    TestManyWiringsInTurn();
    TestSwitchingCombiners();
    TestDot3BumpMapping();
    TestPerPixelSpecular();
    TestFinalCombinerFog();
    TestSignedTextures();
    TestTextureShaderState();
    TestTextureShaderBasics();
    TestDependentReads();
    TestOffsetTextures();
    TestDotProducts();
    TestFixedPointAliases();
    TestPointSpriteOnUnitZero();
    TestLevelOfDetailClamps();
    std::printf("gl_combiners: done, %d passed, %d failed, %d deviations\n", passed, failed, deviations);
    status::Finish();

    GLuint normalMap = BumpNormalMap();
    float angle = 0.0f;
    for (;;) {
        DrawShowcase(normalMap, angle);
        angle += 0.02f;
    }
}
