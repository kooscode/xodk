// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The OpenGL framebuffer object tests on the native context API: EXT_framebuffer_object's completeness statuses and
// errors (with the NV2A's own limits), drawing into colour textures kept swizzled (sides that are powers of two) and
// linearly (other sides, rectangle textures) and reading them back with glReadPixels, glGetTexImage and
// glCopyTexSubImage2D, the image the right way up when sampled on the window, a render-to-texture feedback loop between
// two textures of each kind, depth, stencil and depth-stencil renderbuffers, depth textures as attachments (a
// depth-only framebuffer), mipmap level and cube map face attachments, glGenerateMipmapEXT, culling, scissoring and a
// 16-bit colour target inside framebuffer objects, the window still drawing after them, and the window's back buffer
// sampled as a texture (gl::UseBackBufferAsTexture). Each check prints
// "gl_framebuffers: PASS ..." or "gl_framebuffers: FAIL ..." to the debug output; before the first draw into each kind
// of target it prints "gl_framebuffers: running ...", so a check that stops the GPU on hardware is named. The title
// then keeps showing the last scene.

#include <GL/gl.h>
#include <GL/glext.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <xodk.hpp>
#include <vector>

using namespace xodk::graphics;

namespace {

constexpr int WIDTH = 640;
constexpr int HEIGHT = 480;

int passed = 0;
int failed = 0;

void Report(bool ok, const char *check, const char *detail = "")
{
    if (ok)
        passed++;
    else
        failed++;
    std::printf("gl_framebuffers: %s %s (%s)\n", ok ? "PASS" : "FAIL", check, detail);
}

void Running(const char *check)
{
    std::printf("gl_framebuffers: running %s\n", check);
}

// --- Drawing and reading back

struct Color {
    int red;
    int green;
    int blue;
    int alpha;
};

constexpr Color RED = {255, 0, 0, 255};
constexpr Color GREEN = {0, 255, 0, 255};
constexpr Color BLUE = {0, 0, 255, 255};
constexpr Color WHITE = {255, 255, 255, 255};
constexpr Color BLACK = {0, 0, 0, 255};

// The colour at GL window coordinates (x, y) of the read surface, once the GPU has drawn everything.
Color PixelAt(int x, int y)
{
    uint8_t pixel[4] = {0, 0, 0, 0};
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    return Color{pixel[0], pixel[1], pixel[2], pixel[3]};
}

bool Near(const Color &color, const Color &expected, int tolerance)
{
    return std::abs(color.red - expected.red) <= tolerance && std::abs(color.green - expected.green) <= tolerance
           && std::abs(color.blue - expected.blue) <= tolerance;
}

void CheckColor(const char *check, const Color &color, const Color &expected, int tolerance = 4)
{
    char detail[96];
    std::snprintf(detail, sizeof(detail), "%d %d %d, expected %d %d %d", color.red, color.green, color.blue, expected.red, expected.green, expected.blue);
    Report(Near(color, expected, tolerance), check, detail);
}

void CheckPixel(const char *check, int x, int y, const Color &expected, int tolerance = 4)
{
    CheckColor(check, PixelAt(x, y), expected, tolerance);
}

void CheckError(const char *check, GLenum expected)
{
    GLenum error = glGetError();
    char detail[64];
    std::snprintf(detail, sizeof(detail), "glGetError 0x%04X, expected 0x%04X", error, expected);
    Report(error == expected, check, detail);
}

void CheckStatus(const char *check, GLenum expected)
{
    GLenum status = glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT);
    char detail[64];
    std::snprintf(detail, sizeof(detail), "status 0x%04X, expected 0x%04X", status, expected);
    Report(status == expected, check, detail);
}

// GL's state for drawing into a width x height surface: a window projection (x 0 to width, y 0 to height up), white
// vertices, no texturing, blending, depth or stencil test.
void ResetState(int width, int height)
{
    glViewport(0, 0, width, height);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0.0, width, 0.0, height, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_TEXTURE_RECTANGLE_ARB);
    glDisable(GL_TEXTURE_CUBE_MAP);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_TRUE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
}

void ClearTo(const Color &color)
{
    glClearColor(static_cast<float>(color.red) / 255.0f, static_cast<float>(color.green) / 255.0f, static_cast<float>(color.blue) / 255.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
}

void SetColor(const Color &color)
{
    glColor4ub(static_cast<GLubyte>(color.red), static_cast<GLubyte>(color.green), static_cast<GLubyte>(color.blue), 255);
}

// A quad from (x0, y0) to (x1, y1) at depth z, counter-clockwise, with texture coordinates s0..s1, t0..t1.
void Quad(float x0, float y0, float x1, float y1, float z = 0.0f, float s0 = 0.0f, float t0 = 0.0f, float s1 = 1.0f, float t1 = 1.0f)
{
    glBegin(GL_QUADS);
    glTexCoord2f(s0, t0);
    glVertex3f(x0, y0, z);
    glTexCoord2f(s1, t0);
    glVertex3f(x1, y0, z);
    glTexCoord2f(s1, t1);
    glVertex3f(x1, y1, z);
    glTexCoord2f(s0, t1);
    glVertex3f(x0, y1, z);
    glEnd();
}

// A colour texture of width x height and internalFormat without data, nearest filtering, clamped.
GLuint NewColorTexture(GLenum target, int width, int height, GLenum internalFormat = GL_RGBA8)
{
    GLuint name = 0;
    glGenTextures(1, &name);
    glBindTexture(target, name);
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(target, 0, static_cast<GLint>(internalFormat), width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    return name;
}

GLuint NewRenderbuffer(GLenum internalFormat, int width, int height)
{
    GLuint name = 0;
    glGenRenderbuffersEXT(1, &name);
    glBindRenderbufferEXT(GL_RENDERBUFFER_EXT, name);
    glRenderbufferStorageEXT(GL_RENDERBUFFER_EXT, internalFormat, width, height);
    return name;
}

GLuint NewFramebuffer()
{
    GLuint name = 0;
    glGenFramebuffersEXT(1, &name);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, name);
    return name;
}

void DeleteFramebuffer(GLuint framebuffer)
{
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    glDeleteFramebuffersEXT(1, &framebuffer);
}

// --- Completeness and errors

void TestCompleteness()
{
    glGetError();
    GLint value = 0;
    glGetIntegerv(GL_MAX_COLOR_ATTACHMENTS_EXT, &value);
    Report(value == 1, "GL_MAX_COLOR_ATTACHMENTS_EXT is 1");
    glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE_EXT, &value);
    Report(value == 4096, "GL_MAX_RENDERBUFFER_SIZE_EXT is 4096");
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, 0);
    CheckError("attaching with the window bound: GL_INVALID_OPERATION", GL_INVALID_OPERATION);
    glBindFramebufferEXT(GL_TEXTURE_2D, 1);
    CheckError("glBindFramebufferEXT of another target: GL_INVALID_ENUM", GL_INVALID_ENUM);
    CheckStatus("the window is complete", GL_FRAMEBUFFER_COMPLETE_EXT);

    GLuint framebuffer = NewFramebuffer();
    Report(glIsFramebufferEXT(framebuffer) == GL_TRUE, "glIsFramebufferEXT of a bound framebuffer");
    glGetIntegerv(GL_FRAMEBUFFER_BINDING_EXT, &value);
    Report(value == static_cast<GLint>(framebuffer), "GL_FRAMEBUFFER_BINDING_EXT");
    CheckStatus("no attachment: incomplete, missing attachment", GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT_EXT);
    glClear(GL_COLOR_BUFFER_BIT);
    CheckError("clearing an incomplete framebuffer: GL_INVALID_FRAMEBUFFER_OPERATION_EXT", GL_INVALID_FRAMEBUFFER_OPERATION_EXT);

    GLuint color = NewColorTexture(GL_TEXTURE_2D, 64, 64);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, color, 0);
    CheckStatus("64 x 64 RGBA texture: complete", GL_FRAMEBUFFER_COMPLETE_EXT);
    glGetFramebufferAttachmentParameterivEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE_EXT, &value);
    Report(value == GL_TEXTURE, "attachment type GL_TEXTURE");
    glGetFramebufferAttachmentParameterivEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME_EXT, &value);
    Report(value == static_cast<GLint>(color), "attachment name");

    GLuint depth = NewRenderbuffer(GL_DEPTH_COMPONENT24, 64, 64);
    glGetRenderbufferParameterivEXT(GL_RENDERBUFFER_EXT, GL_RENDERBUFFER_DEPTH_SIZE_EXT, &value);
    Report(value == 24, "depth renderbuffer: 24 depth bits");
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, depth);
    CheckStatus("RGBA texture and depth renderbuffer: complete", GL_FRAMEBUFFER_COMPLETE_EXT);
    glGetIntegerv(GL_DEPTH_BITS, &value);
    Report(value == 24, "GL_DEPTH_BITS of the framebuffer object is 24");

    GLuint small = NewRenderbuffer(GL_DEPTH_COMPONENT24, 32, 32);
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, small);
    CheckStatus("32 x 32 depth with 64 x 64 colour: incomplete, dimensions", GL_FRAMEBUFFER_INCOMPLETE_DIMENSIONS_EXT);
    GLuint depth16 = NewRenderbuffer(GL_DEPTH_COMPONENT16, 64, 64);
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, depth16);
    CheckStatus("16-bit depth with a swizzled 32-bit colour: unsupported", GL_FRAMEBUFFER_UNSUPPORTED_EXT);
    GLuint stencil = NewRenderbuffer(GL_STENCIL_INDEX8_EXT, 64, 64);
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, depth);
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_STENCIL_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, stencil);
    CheckStatus("separate depth and stencil renderbuffers: unsupported", GL_FRAMEBUFFER_UNSUPPORTED_EXT);
    GLuint depthStencil = NewRenderbuffer(GL_DEPTH24_STENCIL8_EXT, 64, 64);
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, depthStencil);
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_STENCIL_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, depthStencil);
    CheckStatus("one depth-stencil renderbuffer at both points: complete", GL_FRAMEBUFFER_COMPLETE_EXT);
    glGetIntegerv(GL_STENCIL_BITS, &value);
    Report(value == 8, "GL_STENCIL_BITS of the framebuffer object is 8");

    GLuint alpha = NewColorTexture(GL_TEXTURE_2D, 64, 64, GL_ALPHA8);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, alpha, 0);
    CheckStatus("GL_ALPHA8 colour texture: incomplete attachment", GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT_EXT);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, 0, 0);
    CheckStatus("no colour attachment, draw buffer GL_COLOR_ATTACHMENT0: incomplete draw buffer", GL_FRAMEBUFFER_INCOMPLETE_DRAW_BUFFER_EXT);
    glDrawBuffer(GL_NONE);
    CheckStatus("no colour attachment, read buffer GL_COLOR_ATTACHMENT0: incomplete read buffer", GL_FRAMEBUFFER_INCOMPLETE_READ_BUFFER_EXT);
    glReadBuffer(GL_NONE);
    CheckStatus("depth-stencil only, draw and read buffers GL_NONE: complete", GL_FRAMEBUFFER_COMPLETE_EXT);
    glDrawBuffer(GL_BACK);
    CheckError("glDrawBuffer(GL_BACK) on a framebuffer object: GL_INVALID_OPERATION", GL_INVALID_OPERATION);
    glDrawBuffer(GL_COLOR_ATTACHMENT0_EXT);
    glReadBuffer(GL_COLOR_ATTACHMENT0_EXT);

    GLuint rectangle = NewColorTexture(GL_TEXTURE_RECTANGLE_ARB, 64, 64);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_RECTANGLE_ARB, rectangle, 0);
    CheckStatus("linear rectangle texture with a swizzled depth-stencil renderbuffer: unsupported", GL_FRAMEBUFFER_UNSUPPORTED_EXT);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, rectangle, 0);
    CheckError("a rectangle texture attached as GL_TEXTURE_2D: GL_INVALID_OPERATION", GL_INVALID_OPERATION);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, 12345, 0);
    CheckError("a texture name without an object: GL_INVALID_OPERATION", GL_INVALID_OPERATION);

    glDeleteTextures(1, &color);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, 0, 0);
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_STENCIL_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, 0);
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, depth);
    glDeleteRenderbuffersEXT(1, &depth);
    glGetFramebufferAttachmentParameterivEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE_EXT, &value);
    Report(value == GL_NONE, "a deleted renderbuffer is detached");
    DeleteFramebuffer(framebuffer);
    Report(glIsFramebufferEXT(framebuffer) == GL_FALSE, "glIsFramebufferEXT after glDeleteFramebuffersEXT");
    GLuint renderbuffers[] = {small, depth16, stencil, depthStencil};
    glDeleteRenderbuffersEXT(4, renderbuffers);
    GLuint textures[] = {alpha, rectangle};
    glDeleteTextures(2, textures);
    CheckError("no error left", GL_NO_ERROR);
}

// --- Drawing into textures

// What a texture target to draw into is: its GL target, size, and how the window samples it (normalised or texel
// coordinates).
struct TargetKind {
    const char *name;
    GLenum target;
    int width;
    int height;
    bool texelCoordinates;
};

constexpr TargetKind SWIZZLED = {"swizzled 64 x 64", GL_TEXTURE_2D, 64, 64, false};
constexpr TargetKind LINEAR = {"linear 100 x 60", GL_TEXTURE_2D, 100, 60, false};
constexpr TargetKind RECTANGLE = {"linear rectangle 96 x 64", GL_TEXTURE_RECTANGLE_ARB, 96, 64, true};

// Draws the bound texture of kind on the window as a quad from (x, y), size x size.
void DrawTextureOnWindow(const TargetKind &kind, GLuint texture, float x, float y, float size)
{
    glBindTexture(kind.target, texture);
    glEnable(kind.target);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    float s1 = kind.texelCoordinates ? static_cast<float>(kind.width) : 1.0f;
    float t1 = kind.texelCoordinates ? static_cast<float>(kind.height) : 1.0f;
    Quad(x, y, x + size, y + size, 0.0f, 0.0f, 0.0f, s1, t1);
    glDisable(kind.target);
}

// Draws into a texture of kind: red, its lower left quadrant green; reads it back through the framebuffer object and
// glGetTexImage; then samples it on the window, which must show green at the lower left.
void TestDrawIntoTexture(const TargetKind &kind, float windowX)
{
    char check[128];
    GLuint texture = NewColorTexture(kind.target, kind.width, kind.height);
    GLuint framebuffer = NewFramebuffer();
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, kind.target, texture, 0);
    std::snprintf(check, sizeof(check), "%s: complete", kind.name);
    CheckStatus(check, GL_FRAMEBUFFER_COMPLETE_EXT);
    std::snprintf(check, sizeof(check), "%s: clear and draw", kind.name);
    Running(check);
    ResetState(kind.width, kind.height);
    ClearTo(RED);
    SetColor(GREEN);
    // Culling stays right side up: a counter-clockwise quad is a front face inside the framebuffer object too.
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    Quad(0.0f, 0.0f, static_cast<float>(kind.width) / 2.0f, static_cast<float>(kind.height) / 2.0f);
    glDisable(GL_CULL_FACE);
    int lowX = kind.width / 4;
    int lowY = kind.height / 4;
    int highX = kind.width * 3 / 4;
    int highY = kind.height * 3 / 4;
    std::snprintf(check, sizeof(check), "%s: glReadPixels lower left is the green quad (culling kept it)", kind.name);
    CheckPixel(check, lowX, lowY, GREEN);
    std::snprintf(check, sizeof(check), "%s: glReadPixels upper right is the red clear", kind.name);
    CheckPixel(check, highX, highY, RED);
    std::snprintf(check, sizeof(check), "%s: glReadPixels upper left is red", kind.name);
    CheckPixel(check, lowX, highY, RED);
    // The scissor box counts from the framebuffer object's bottom too.
    glEnable(GL_SCISSOR_TEST);
    glScissor(kind.width / 2, kind.height / 2, kind.width / 2, kind.height / 2);
    ClearTo(BLUE);
    glDisable(GL_SCISSOR_TEST);
    std::snprintf(check, sizeof(check), "%s: scissored clear of the upper right", kind.name);
    CheckPixel(check, highX, highY, BLUE);
    std::snprintf(check, sizeof(check), "%s: the scissored clear left the lower left", kind.name);
    CheckPixel(check, lowX, lowY, GREEN);

    std::vector<uint8_t> texels(static_cast<size_t>(kind.width) * kind.height * 4);
    glBindTexture(kind.target, texture);
    glGetTexImage(kind.target, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels.data());
    auto texelAt = [&](int x, int y) {
        const uint8_t *texel = &texels[(static_cast<size_t>(y) * kind.width + x) * 4];
        return Color{texel[0], texel[1], texel[2], texel[3]};
    };
    std::snprintf(check, sizeof(check), "%s: glGetTexImage row 0 starts green", kind.name);
    CheckColor(check, texelAt(lowX, lowY), GREEN);
    std::snprintf(check, sizeof(check), "%s: glGetTexImage top right is blue", kind.name);
    CheckColor(check, texelAt(highX, highY), BLUE);

    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    ResetState(WIDTH, HEIGHT);
    DrawTextureOnWindow(kind, texture, windowX, 300.0f, 128.0f);
    std::snprintf(check, sizeof(check), "%s: sampled on the window, lower left is green", kind.name);
    CheckPixel(check, static_cast<int>(windowX) + 32, 300 + 32, GREEN);
    std::snprintf(check, sizeof(check), "%s: sampled on the window, upper right is blue", kind.name);
    CheckPixel(check, static_cast<int>(windowX) + 96, 300 + 96, BLUE);
    DeleteFramebuffer(framebuffer);
    glDeleteTextures(1, &texture);
}

// Two textures of kind drawn into each other in turn: each pass draws the other texture with its red halved and 40
// added to its green, so after four passes red is 255 / 16 and green 160.
void TestFeedbackLoop(const TargetKind &kind)
{
    char check[128];
    GLuint textures[2] = {NewColorTexture(kind.target, kind.width, kind.height), NewColorTexture(kind.target, kind.width, kind.height)};
    GLuint framebuffers[2] = {0, 0};
    glGenFramebuffersEXT(2, framebuffers);
    for (int index = 0; index < 2; index++) {
        glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, framebuffers[index]);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, kind.target, textures[index], 0);
    }
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, framebuffers[0]);
    ResetState(kind.width, kind.height);
    ClearTo(Color{255, 0, 0, 255});
    std::snprintf(check, sizeof(check), "%s: feedback loop", kind.name);
    Running(check);
    int red = 255;
    int green = 0;
    for (int pass = 1; pass <= 4; pass++) {
        int from = (pass - 1) % 2;
        int to = pass % 2;
        glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, framebuffers[to]);
        ResetState(kind.width, kind.height);
        ClearTo(BLACK);
        glBindTexture(kind.target, textures[from]);
        glEnable(kind.target);
        // REPLACE's texture times (0.5, 1, 1), plus (0, 40, 0) from a second, blended pass.
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
        glColor4f(0.5f, 1.0f, 1.0f, 1.0f);
        float s1 = kind.texelCoordinates ? static_cast<float>(kind.width) : 1.0f;
        float t1 = kind.texelCoordinates ? static_cast<float>(kind.height) : 1.0f;
        Quad(0.0f, 0.0f, static_cast<float>(kind.width), static_cast<float>(kind.height), 0.0f, 0.0f, 0.0f, s1, t1);
        glDisable(kind.target);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        glColor4ub(0, 40, 0, 255);
        Quad(0.0f, 0.0f, static_cast<float>(kind.width), static_cast<float>(kind.height));
        glDisable(GL_BLEND);
        red = red / 2;
        green = green + 40;
        Color expected{red, green, 0, 255};
        std::snprintf(check, sizeof(check), "%s: feedback pass %d", kind.name, pass);
        CheckPixel(check, kind.width / 2, kind.height / 2, expected, 6);
    }
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    glDeleteFramebuffersEXT(2, framebuffers);
    glDeleteTextures(2, textures);
}

// --- Depth and stencil attachments

// A colour texture with a depth (or depth-stencil) renderbuffer: the depth test inside the framebuffer object.
void TestDepthAttachment(GLenum depthFormat, const char *name, int size)
{
    char check[128];
    GLuint color = NewColorTexture(GL_TEXTURE_2D, size, size);
    GLuint depth = NewRenderbuffer(depthFormat, size, size);
    GLuint framebuffer = NewFramebuffer();
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, color, 0);
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, depth);
    std::snprintf(check, sizeof(check), "%s depth renderbuffer: complete", name);
    CheckStatus(check, GL_FRAMEBUFFER_COMPLETE_EXT);
    std::snprintf(check, sizeof(check), "%s depth renderbuffer: depth test", name);
    Running(check);
    ResetState(size, size);
    glClearDepth(1.0);
    glClear(GL_DEPTH_BUFFER_BIT);
    ClearTo(BLACK);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    // glOrtho's near and far are -1 and 1: z 0 is depth 0.5, 0.6 is 0.2, -0.6 is 0.8.
    SetColor(GREEN);
    Quad(0.0f, 0.0f, static_cast<float>(size), static_cast<float>(size), 0.0f);
    SetColor(RED);
    Quad(0.0f, 0.0f, static_cast<float>(size), static_cast<float>(size), -0.6f);
    SetColor(BLUE);
    Quad(0.0f, 0.0f, static_cast<float>(size) / 2.0f, static_cast<float>(size), 0.6f);
    glDisable(GL_DEPTH_TEST);
    std::snprintf(check, sizeof(check), "%s depth renderbuffer: the farther quad is hidden", name);
    CheckPixel(check, size * 3 / 4, size / 2, GREEN);
    std::snprintf(check, sizeof(check), "%s depth renderbuffer: the nearer quad shows", name);
    CheckPixel(check, size / 4, size / 2, BLUE);
    DeleteFramebuffer(framebuffer);
    glDeleteRenderbuffersEXT(1, &depth);
    glDeleteTextures(1, &color);
}

// A depth-stencil renderbuffer: a stencil mask drawn with colour writes off, then a quad where the stencil is 1.
void TestStencilAttachment()
{
    constexpr int SIZE = 64;
    GLuint color = NewColorTexture(GL_TEXTURE_2D, SIZE, SIZE);
    GLuint depthStencil = NewRenderbuffer(GL_DEPTH24_STENCIL8_EXT, SIZE, SIZE);
    GLuint framebuffer = NewFramebuffer();
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, color, 0);
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, depthStencil);
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_STENCIL_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, depthStencil);
    CheckStatus("depth-stencil renderbuffer: complete", GL_FRAMEBUFFER_COMPLETE_EXT);
    Running("depth-stencil renderbuffer: stencil test");
    ResetState(SIZE, SIZE);
    glClearStencil(0);
    glClear(GL_STENCIL_BUFFER_BIT);
    ClearTo(BLACK);
    glEnable(GL_STENCIL_TEST);
    glStencilFunc(GL_ALWAYS, 1, 0xFF);
    glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    Quad(0.0f, 0.0f, SIZE / 2.0f, static_cast<float>(SIZE));
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glStencilFunc(GL_EQUAL, 1, 0xFF);
    glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    SetColor(WHITE);
    Quad(0.0f, 0.0f, static_cast<float>(SIZE), static_cast<float>(SIZE));
    glDisable(GL_STENCIL_TEST);
    CheckPixel("depth-stencil renderbuffer: the stencilled half is drawn", SIZE / 4, SIZE / 2, WHITE);
    CheckPixel("depth-stencil renderbuffer: the other half is not", SIZE * 3 / 4, SIZE / 2, BLACK);
    DeleteFramebuffer(framebuffer);
    glDeleteRenderbuffersEXT(1, &depthStencil);
    glDeleteTextures(1, &color);
}

// A depth texture as the only attachment (draw and read buffers GL_NONE): a quad's depth drawn into it, then read on the
// window as luminance (no compare: the depth's top 8 bits).
void TestDepthTextureAttachment(GLenum internalFormat, const char *name)
{
    constexpr int SIZE = 64;
    char check[128];
    GLuint depth = 0;
    glGenTextures(1, &depth);
    glBindTexture(GL_TEXTURE_2D, depth);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(internalFormat), SIZE, SIZE, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
    GLuint framebuffer = NewFramebuffer();
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_TEXTURE_2D, depth, 0);
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
    std::snprintf(check, sizeof(check), "%s depth texture alone: complete", name);
    CheckStatus(check, GL_FRAMEBUFFER_COMPLETE_EXT);
    std::snprintf(check, sizeof(check), "%s depth texture alone: depth-only draw", name);
    Running(check);
    ResetState(SIZE, SIZE);
    glClearDepth(1.0);
    glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_ALWAYS);
    // z 0 is depth 0.5 (glOrtho -1 to 1): the left half 0.5, the right half 1 (the clear).
    Quad(0.0f, 0.0f, SIZE / 2.0f, static_cast<float>(SIZE), 0.0f);
    glDisable(GL_DEPTH_TEST);
    uint8_t pixel[4] = {0, 0, 0, 0};
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    std::snprintf(check, sizeof(check), "%s depth texture alone: glReadPixels with read buffer GL_NONE is GL_INVALID_OPERATION", name);
    CheckError(check, GL_INVALID_OPERATION);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    ResetState(WIDTH, HEIGHT);
    ClearTo(BLACK);
    glBindTexture(GL_TEXTURE_2D, depth);
    glTexParameteri(GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE, GL_LUMINANCE);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    Quad(0.0f, 0.0f, 128.0f, 128.0f);
    glDisable(GL_TEXTURE_2D);
    std::snprintf(check, sizeof(check), "%s depth texture alone: the quad's depth samples as 0.5", name);
    CheckPixel(check, 32, 64, Color{128, 128, 128, 255}, 3);
    std::snprintf(check, sizeof(check), "%s depth texture alone: the clear's depth samples as 1", name);
    CheckPixel(check, 96, 64, WHITE, 3);
    DeleteFramebuffer(framebuffer);
    glDeleteTextures(1, &depth);
}

// --- Levels, faces, copies and formats

// Level 1 (32 x 32) of a 64 x 64 texture with its levels, then glGenerateMipmapEXT from a level 0 drawn into.
void TestMipmapLevels()
{
    std::vector<uint8_t> image(64 * 64 * 4, 255);
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, GL_TRUE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, image.data());
    glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, GL_FALSE);
    GLuint framebuffer = NewFramebuffer();
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, texture, 1);
    CheckStatus("level 1 attachment: complete", GL_FRAMEBUFFER_COMPLETE_EXT);
    Running("level 1 attachment: clear");
    ResetState(32, 32);
    ClearTo(BLUE);
    CheckPixel("level 1 attachment: glReadPixels", 16, 16, BLUE);
    std::vector<uint8_t> level(32 * 32 * 4);
    glBindTexture(GL_TEXTURE_2D, texture);
    glGetTexImage(GL_TEXTURE_2D, 1, GL_RGBA, GL_UNSIGNED_BYTE, level.data());
    CheckColor("level 1 attachment: glGetTexImage of level 1", Color{level[0], level[1], level[2], level[3]}, BLUE);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, image.data());
    CheckColor("level 1 attachment: level 0 kept its texels", Color{image[0], image[1], image[2], image[3]}, WHITE);

    // glGenerateMipmapEXT: level 0 drawn green, the levels below it follow.
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, texture, 0);
    ResetState(64, 64);
    ClearTo(GREEN);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    glBindTexture(GL_TEXTURE_2D, texture);
    glGenerateMipmapEXT(GL_TEXTURE_2D);
    CheckError("glGenerateMipmapEXT", GL_NO_ERROR);
    std::vector<uint8_t> small(8 * 8 * 4);
    glGetTexImage(GL_TEXTURE_2D, 3, GL_RGBA, GL_UNSIGNED_BYTE, small.data());
    CheckColor("glGenerateMipmapEXT: level 3 is green", Color{small[0], small[1], small[2], small[3]}, GREEN);
    glDeleteFramebuffersEXT(1, &framebuffer);

    // A texture made without levels gets them all.
    GLuint plain = NewColorTexture(GL_TEXTURE_2D, 16, 16);
    framebuffer = NewFramebuffer();
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, plain, 0);
    ResetState(16, 16);
    ClearTo(RED);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    glBindTexture(GL_TEXTURE_2D, plain);
    glGenerateMipmapEXT(GL_TEXTURE_2D);
    GLint width = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 4, GL_TEXTURE_WIDTH, &width);
    Report(width == 1, "glGenerateMipmapEXT defines every level down to 1 x 1");
    uint8_t texel[4] = {0, 0, 0, 0};
    glGetTexImage(GL_TEXTURE_2D, 4, GL_RGBA, GL_UNSIGNED_BYTE, texel);
    CheckColor("glGenerateMipmapEXT: the 1 x 1 level is red", Color{texel[0], texel[1], texel[2], texel[3]}, RED);
    DeleteFramebuffer(framebuffer);
    GLuint textures[] = {texture, plain};
    glDeleteTextures(2, textures);
}

// Each face of a 32 x 32 cube map cleared to its own colour, read back with glGetTexImage.
void TestCubeFaces()
{
    GLuint cube = 0;
    glGenTextures(1, &cube);
    glBindTexture(GL_TEXTURE_CUBE_MAP, cube);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    for (int face = 0; face < 6; face++)
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + static_cast<GLenum>(face), 0, GL_RGBA8, 32, 32, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    GLuint framebuffer = NewFramebuffer();
    Running("cube map faces");
    for (int face = 0; face < 6; face++) {
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_CUBE_MAP_POSITIVE_X + static_cast<GLenum>(face), cube, 0);
        ResetState(32, 32);
        ClearTo(Color{face * 40, 255 - face * 40, 100, 255});
    }
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    glBindTexture(GL_TEXTURE_CUBE_MAP, cube);
    std::vector<uint8_t> texels(32 * 32 * 4);
    for (int face = 0; face < 6; face++) {
        glGetTexImage(GL_TEXTURE_CUBE_MAP_POSITIVE_X + static_cast<GLenum>(face), 0, GL_RGBA, GL_UNSIGNED_BYTE, texels.data());
        char check[64];
        std::snprintf(check, sizeof(check), "cube map face %d", face);
        CheckColor(check, Color{texels[528 * 4], texels[528 * 4 + 1], texels[528 * 4 + 2], 255}, Color{face * 40, 255 - face * 40, 100, 255});
    }
    glDeleteFramebuffersEXT(1, &framebuffer);
    glDeleteTextures(1, &cube);
}

// glCopyTexSubImage2D from a framebuffer object into another texture, and a 16-bit (R5G6B5) colour target.
void TestCopiesAndFormats()
{
    GLuint source = NewColorTexture(GL_TEXTURE_2D, 32, 32);
    GLuint framebuffer = NewFramebuffer();
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, source, 0);
    ResetState(32, 32);
    ClearTo(Color{40, 80, 200, 255});
    GLuint copy = NewColorTexture(GL_TEXTURE_2D, 32, 32);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, 32, 32);
    CheckError("glCopyTexSubImage2D from a framebuffer object", GL_NO_ERROR);
    std::vector<uint8_t> texels(32 * 32 * 4);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels.data());
    CheckColor("glCopyTexSubImage2D copied the framebuffer object's colour", Color{texels[0], texels[1], texels[2], 255}, Color{40, 80, 200, 255});

    GLuint sixteen = NewColorTexture(GL_TEXTURE_2D, 32, 32, GL_RGB5);
    GLuint depth16 = NewRenderbuffer(GL_DEPTH_COMPONENT16, 32, 32);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, sixteen, 0);
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, depth16);
    CheckStatus("R5G6B5 texture with a 16-bit depth renderbuffer: complete", GL_FRAMEBUFFER_COMPLETE_EXT);
    GLint bits = 0;
    glGetIntegerv(GL_GREEN_BITS, &bits);
    Report(bits == 6, "GL_GREEN_BITS of the R5G6B5 target is 6");
    Running("R5G6B5 target");
    ResetState(32, 32);
    glClear(GL_DEPTH_BUFFER_BIT);
    ClearTo(BLACK);
    glEnable(GL_DEPTH_TEST);
    SetColor(Color{255, 128, 0, 255});
    Quad(0.0f, 0.0f, 32.0f, 32.0f);
    glDisable(GL_DEPTH_TEST);
    CheckPixel("R5G6B5 target draws", 16, 16, Color{255, 128, 0, 255}, 9);
    DeleteFramebuffer(framebuffer);
    glDeleteRenderbuffersEXT(1, &depth16);
    GLuint textures[] = {source, copy, sixteen};
    glDeleteTextures(3, textures);
}

// The window draws and reads as before after the framebuffer objects.
void TestWindowAfter()
{
    ResetState(WIDTH, HEIGHT);
    ClearTo(BLACK);
    glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    SetColor(Color{200, 100, 50, 255});
    Quad(100.0f, 100.0f, 200.0f, 200.0f);
    glDisable(GL_DEPTH_TEST);
    CheckPixel("the window after the framebuffer objects", 150, 150, Color{200, 100, 50, 255});
    GLint value = -1;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING_EXT, &value);
    Report(value == 0, "GL_FRAMEBUFFER_BINDING_EXT is 0 again");
    glGetIntegerv(GL_DEPTH_BITS, &value);
    Report(value == 24, "GL_DEPTH_BITS of the window is 24");
    CheckError("no error left", GL_NO_ERROR);
}

// The window's back buffer as a texture (gl::UseBackBufferAsTexture): a pass into a framebuffer object samples what the
// window holds, row 0 at the top of the screen, and the texture is the next back buffer after a swap.
void TestBackBufferTexture()
{
    Running("the window's back buffer as a texture");
    ResetState(WIDTH, HEIGHT);
    ClearTo(BLACK);
    SetColor(RED);
    Quad(0.0f, 0.0f, 320.0f, 360.0f);
    SetColor(GREEN);
    Quad(320.0f, 0.0f, 640.0f, 360.0f);
    SetColor(BLUE);
    Quad(0.0f, 360.0f, 640.0f, 480.0f);

    GLuint window = 0;
    glGenTextures(1, &window);
    glBindTexture(GL_TEXTURE_RECTANGLE_ARB, window);
    glTexParameteri(GL_TEXTURE_RECTANGLE_ARB, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_RECTANGLE_ARB, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_RECTANGLE_ARB, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_RECTANGLE_ARB, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    Report(gl::UseBackBufferAsTexture(), "a rectangle texture becomes the back buffer");
    GLint size = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_RECTANGLE_ARB, 0, GL_TEXTURE_WIDTH, &size);
    Report(size == WIDTH, "the texture is the window's width");
    glGetTexLevelParameteriv(GL_TEXTURE_RECTANGLE_ARB, 0, GL_TEXTURE_HEIGHT, &size);
    Report(size == HEIGHT, "the texture is the window's height");

    GLuint target = NewColorTexture(GL_TEXTURE_2D, 64, 64);
    GLuint framebuffer = NewFramebuffer();
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, target, 0);
    CheckStatus("a framebuffer object to sample the window into", GL_FRAMEBUFFER_COMPLETE_EXT);
    // The whole window onto the whole target: the quad's lower edge takes row 0, the top of the screen.
    auto sampleWindow = [window]() {
        ResetState(64, 64);
        ClearTo(BLACK);
        glBindTexture(GL_TEXTURE_RECTANGLE_ARB, window);
        glEnable(GL_TEXTURE_RECTANGLE_ARB);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
        Quad(0.0f, 0.0f, 64.0f, 64.0f, 0.0f, 0.0f, 0.0f, static_cast<float>(WIDTH), static_cast<float>(HEIGHT));
        glDisable(GL_TEXTURE_RECTANGLE_ARB);
    };
    sampleWindow();
    CheckPixel("row 0 of the back buffer texture is the top of the screen", 16, 8, BLUE);
    CheckPixel("the back buffer texture's left half", 16, 56, RED);
    CheckPixel("the back buffer texture's right half", 48, 56, GREEN);

    // After a swap the texture is the buffer the new frame is drawn into.
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    gl::SwapBuffers();
    ResetState(WIDTH, HEIGHT);
    ClearTo(Color{200, 100, 50, 255});
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, framebuffer);
    sampleWindow();
    CheckPixel("the texture follows the back buffer after a swap", 32, 32, Color{200, 100, 50, 255});
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    gl::SwapBuffers();
    ResetState(WIDTH, HEIGHT);
    ClearTo(Color{30, 60, 90, 255});
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, framebuffer);
    sampleWindow();
    CheckPixel("and after a second swap", 32, 32, Color{30, 60, 90, 255});

    // The window's memory is the GPU's to write: uploads are refused, and a new image gives the texture its own storage.
    CheckError("no error from sampling the window", GL_NO_ERROR);
    glBindTexture(GL_TEXTURE_RECTANGLE_ARB, window);
    const uint8_t texel[4] = {255, 255, 255, 255};
    glTexSubImage2D(GL_TEXTURE_RECTANGLE_ARB, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, texel);
    CheckError("glTexSubImage2D into the back buffer texture", GL_INVALID_OPERATION);
    glTexImage2D(GL_TEXTURE_RECTANGLE_ARB, 0, GL_RGBA8, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexSubImage2D(GL_TEXTURE_RECTANGLE_ARB, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, texel);
    CheckError("glTexImage2D gives the texture its own storage", GL_NO_ERROR);
    Report(gl::UseBackBufferAsTexture(), "the texture becomes the back buffer a second time");
    DeleteFramebuffer(framebuffer);
    glDeleteTextures(1, &target);
    glDeleteTextures(1, &window);
    glBindTexture(GL_TEXTURE_RECTANGLE_ARB, 0);
    Report(!gl::UseBackBufferAsTexture(), "texture 0 is refused");
    ResetState(WIDTH, HEIGHT);
    ClearTo(BLACK);
    SetColor(Color{10, 220, 120, 255});
    Quad(100.0f, 100.0f, 200.0f, 200.0f);
    CheckPixel("the window draws after its texture is deleted", 150, 150, Color{10, 220, 120, 255});
    CheckError("no error left by the back buffer texture", GL_NO_ERROR);
}

// The scene the title keeps showing: a texture drawn into each frame, on a spinning quad.
void DrawShowcase(GLuint texture, GLuint framebuffer, int frame)
{
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, framebuffer);
    ResetState(64, 64);
    ClearTo(Color{(frame * 3) % 256, 64, 160, 255});
    SetColor(WHITE);
    Quad(16.0f, 16.0f, 48.0f, 48.0f);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    ResetState(WIDTH, HEIGHT);
    ClearTo(BLACK);
    glMatrixMode(GL_MODELVIEW);
    glTranslatef(320.0f, 240.0f, 0.0f);
    glRotatef(static_cast<float>(frame), 0.0f, 0.0f, 1.0f);
    glBindTexture(GL_TEXTURE_2D, texture);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    Quad(-150.0f, -150.0f, 150.0f, 150.0f);
    glDisable(GL_TEXTURE_2D);
    gl::SwapBuffers();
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
        std::printf("gl_framebuffers: no context: %s\n", gl::DescribeContextResult(result));
        return 1;
    }
    std::printf("gl_framebuffers: start\n");
    const char *extensions = reinterpret_cast<const char *>(glGetString(GL_EXTENSIONS));
    Report(extensions != nullptr && std::strstr(extensions, "GL_EXT_framebuffer_object") != nullptr, "GL_EXTENSIONS lists GL_EXT_framebuffer_object");
    TestCompleteness();
    ResetState(WIDTH, HEIGHT);
    ClearTo(BLACK);
    TestDrawIntoTexture(SWIZZLED, 40.0f);
    TestDrawIntoTexture(LINEAR, 200.0f);
    TestDrawIntoTexture(RECTANGLE, 360.0f);
    TestFeedbackLoop(SWIZZLED);
    TestFeedbackLoop(LINEAR);
    TestFeedbackLoop(RECTANGLE);
    TestDepthAttachment(GL_DEPTH_COMPONENT24, "24-bit swizzled", 64);
    TestDepthAttachment(GL_DEPTH_COMPONENT24, "24-bit linear", 48);
    TestStencilAttachment();
    TestDepthTextureAttachment(GL_DEPTH_COMPONENT24, "24-bit");
    TestDepthTextureAttachment(GL_DEPTH_COMPONENT16, "16-bit");
    TestMipmapLevels();
    TestCubeFaces();
    TestCopiesAndFormats();
    TestWindowAfter();
    TestBackBufferTexture();
    std::printf("gl_framebuffers: done, %d passed, %d failed\n", passed, failed);

    GLuint texture = NewColorTexture(GL_TEXTURE_2D, 64, 64);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    GLuint framebuffer = 0;
    glGenFramebuffersEXT(1, &framebuffer);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, framebuffer);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, texture, 0);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    for (int frame = 0;; frame++)
        DrawShowcase(texture, framebuffer, frame);
}
