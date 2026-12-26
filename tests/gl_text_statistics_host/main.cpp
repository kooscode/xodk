// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The OpenGL helpers' CPU parts on the build machine: the text helper's font texture (the overlay font's glyphs at
// their cells), its glyph quads (positions, texture coordinates, colours, spaces, new lines, tabs, unknown characters,
// shadows, outlines) and MeasureString; the frame statistics' averages (MakeFrameReport), passes (FindPass, AddGpuFrame,
// KeepPassNames) and report line (FormatFrameReport).
// Each check prints "gl_text_statistics_host: PASS name" or "gl_text_statistics_host: FAIL name: why"; the exit status
// is the number of failures.

#include "engines/opengl/statistics/frame_period.h"
#include "engines/opengl/text/text_layout.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace xodk::graphics;

namespace {

int failures = 0;
int passes = 0;

void Check(bool passed, const std::string &name, const std::string &why = "")
{
    if (passed) {
        passes++;
        std::printf("gl_text_statistics_host: PASS %s\n", name.c_str());
    } else {
        failures++;
        std::printf("gl_text_statistics_host: FAIL %s: %s\n", name.c_str(), why.c_str());
    }
}

bool Near(float value, float expected)
{
    return std::fabs(value - expected) < 1e-4f;
}

std::string DescribeVertex(const gl::GlyphVertex &vertex)
{
    char text[160];
    std::snprintf(text, sizeof(text), "(%g, %g) uv (%g, %g) rgba %02x %02x %02x %02x", static_cast<double>(vertex.x), static_cast<double>(vertex.y),
                  static_cast<double>(vertex.u), static_cast<double>(vertex.v), vertex.color[0], vertex.color[1], vertex.color[2], vertex.color[3]);
    return text;
}

// --- The font texture

// The overlay font as text_layout.cpp reads it.
constexpr uint8_t FONT[] = {
#include "graphics/gpu/overlay_font.inc"
};

gl::GlyphVertex Corner(const std::vector<gl::GlyphVertex> &vertices, size_t index)
{
    return index < vertices.size() ? vertices[index] : gl::GlyphVertex{};
}

void TestFontTexels()
{
    static uint8_t texels[gl::FONT_TEXTURE_HEIGHT][gl::FONT_TEXTURE_WIDTH];
    gl::MakeFontTexels(texels);
    bool matches = true;
    for (int glyph = 0; glyph < gl::GLYPH_COUNT; glyph++) {
        int left = (glyph % gl::FONT_COLUMNS) * 8;
        int top = (glyph / gl::FONT_COLUMNS) * 8;
        for (int row = 0; row < 8; row++) {
            for (int pixel = 0; pixel < 8; pixel++) {
                bool set = (FONT[(0x20 + glyph) * 8 + row] & (0x80 >> pixel)) != 0;
                matches = matches && texels[top + row][left + pixel] == (set ? 0xFF : 0x00);
            }
        }
    }
    Check(matches, "every glyph's texels are the overlay font's pixels at its cell");
    int lit = 0;
    for (int row = 0; row < 8; row++) {
        for (int pixel = 8; pixel < 16; pixel++)
            lit += texels[16 + row][pixel] != 0 ? 1 : 0;
    }
    Check(lit > 10, "'A' (glyph 33: column 1, row 2) has pixels", std::to_string(lit));
    bool emptyBelow = true;
    for (int row = 48; row < gl::FONT_TEXTURE_HEIGHT; row++) {
        for (int pixel = 0; pixel < gl::FONT_TEXTURE_WIDTH; pixel++)
            emptyBelow = emptyBelow && texels[row][pixel] == 0;
    }
    Check(emptyBelow, "the rows below the six glyph rows are empty");
}

// --- Glyph quads

void TestLayout()
{
    std::vector<gl::GlyphVertex> vertices;
    gl::TextStyle style{2.0f, 0x80FF4020, 0};
    size_t added = gl::LayOutText("AB", 10.0f, 20.0f, style, vertices);
    Check(added == 8 && vertices.size() == 8, "two glyphs: eight corners", std::to_string(vertices.size()));
    gl::GlyphVertex topLeft = Corner(vertices, 0);
    gl::GlyphVertex bottomRight = Corner(vertices, 2);
    Check(Near(topLeft.x, 10.0f) && Near(topLeft.y, 20.0f) && Near(bottomRight.x, 26.0f) && Near(bottomRight.y, 36.0f),
          "the first glyph covers 16 x 16 pixels at (10, 20)", DescribeVertex(topLeft) + " to " + DescribeVertex(bottomRight));
    Check(Near(topLeft.u, 0.0625f) && Near(topLeft.v, 0.25f) && Near(bottomRight.u, 0.125f) && Near(bottomRight.v, 0.375f), "'A' samples its cell",
          DescribeVertex(topLeft) + " to " + DescribeVertex(bottomRight));
    Check(topLeft.color[0] == 0xFF && topLeft.color[1] == 0x40 && topLeft.color[2] == 0x20 && topLeft.color[3] == 0x80,
          "0xAARRGGBB becomes red, green, blue, alpha bytes", DescribeVertex(topLeft));
    Check(Near(Corner(vertices, 4).x, 26.0f), "the second glyph follows 8 font pixels on", DescribeVertex(Corner(vertices, 4)));

    vertices.clear();
    gl::LayOutText("A B", 10.0f, 20.0f, style, vertices);
    Check(vertices.size() == 8 && Near(Corner(vertices, 4).x, 42.0f), "a space adds no quad but moves on", DescribeVertex(Corner(vertices, 4)));

    vertices.clear();
    gl::LayOutText("A\nB", 10.0f, 20.0f, style, vertices);
    Check(Near(Corner(vertices, 4).x, 10.0f) && Near(Corner(vertices, 4).y, 40.0f), "a new line starts 10 font pixels lower at the left",
          DescribeVertex(Corner(vertices, 4)));

    vertices.clear();
    gl::LayOutText("A\tB", 0.0f, 0.0f, style, vertices);
    Check(Near(Corner(vertices, 4).x, 64.0f), "a tab moves to the next column of four", DescribeVertex(Corner(vertices, 4)));

    vertices.clear();
    gl::LayOutText("\x01\xC9", 0.0f, 0.0f, style, vertices);
    float questionU = static_cast<float>(('?' - 0x20) % 16) / 16.0f;
    float questionV = static_cast<float>(('?' - 0x20) / 16) / 8.0f;
    Check(vertices.size() == 8 && Near(Corner(vertices, 0).u, questionU) && Near(Corner(vertices, 0).v, questionV) && Near(Corner(vertices, 4).u, questionU),
          "characters outside printable ASCII draw as '?'", DescribeVertex(Corner(vertices, 0)));

    vertices.clear();
    gl::TextStyle shadowed{3.0f, 0xFFFFFFFF, 0xC0000000};
    gl::LayOutText("Hi", 5.0f, 6.0f, shadowed, vertices);
    Check(vertices.size() == 16, "a shadow doubles the quads", std::to_string(vertices.size()));
    Check(Near(Corner(vertices, 0).x, 8.0f) && Near(Corner(vertices, 0).y, 9.0f) && Corner(vertices, 0).color[3] == 0xC0 && Corner(vertices, 0).color[0] == 0,
          "the shadow comes first, one font pixel right and down, in its colour", DescribeVertex(Corner(vertices, 0)));
    Check(Near(Corner(vertices, 8).x, 5.0f) && Corner(vertices, 8).color[0] == 0xFF, "the text follows its shadow", DescribeVertex(Corner(vertices, 8)));

    vertices.clear();
    gl::LayOutText("Hi", 0.0f, 0.0f, gl::TextStyle{1.0f, 0xFFFFFFFF, 0x00FF0000}, vertices);
    Check(vertices.size() == 8, "a shadow with alpha 0 is not drawn", std::to_string(vertices.size()));

    vertices.clear();
    gl::LayOutText("Hi", 10.0f, 20.0f, gl::TextStyle{.scale = 2.0f, .color = 0xFFFFFFFF, .outlineColor = 0xFF102030}, vertices);
    Check(vertices.size() == 40, "an outline adds four copies of each glyph", std::to_string(vertices.size()));
    // Two glyphs a copy: eight corners from one copy to the next.
    bool placed = Near(Corner(vertices, 0).x, 8.0f) && Near(Corner(vertices, 0).y, 20.0f) && Near(Corner(vertices, 8).x, 12.0f) &&
                  Near(Corner(vertices, 16).y, 18.0f) && Near(Corner(vertices, 24).y, 22.0f);
    Check(placed && Corner(vertices, 0).color[0] == 0x10 && Corner(vertices, 0).color[2] == 0x30,
          "the outline goes one font pixel left, right, up and down, in its colour", DescribeVertex(Corner(vertices, 16)));
    Check(Near(Corner(vertices, 32).x, 10.0f) && Near(Corner(vertices, 32).y, 20.0f) && Corner(vertices, 32).color[0] == 0xFF,
          "the text comes over its outline", DescribeVertex(Corner(vertices, 32)));

    vertices.clear();
    gl::LayOutText("Hi", 0.0f, 0.0f, gl::TextStyle{.scale = 1.0f, .shadowColor = 0x80000000, .outlineColor = 0xFF000000}, vertices);
    Check(vertices.size() == 48 && Corner(vertices, 0).color[3] == 0x80 && Corner(vertices, 8).color[3] == 0xFF,
          "shadow, outline and text: the shadow first", std::to_string(vertices.size()));

    vertices.clear();
    gl::LayOutText("Hi", 0.0f, 0.0f, gl::TextStyle{.scale = 1.0f, .outlineColor = 0x00FFFFFF}, vertices);
    Check(vertices.size() == 8, "an outline with alpha 0 is not drawn", std::to_string(vertices.size()));
}

void TestMeasure()
{
    gl::TextSize score = gl::MeasureString("Score 100", 2.0f);
    Check(Near(score.width, 144.0f) && Near(score.height, 16.0f), "\"Score 100\" at scale 2 is 144 x 16",
          std::to_string(score.width) + " x " + std::to_string(score.height));
    gl::TextSize lines = gl::MeasureString("AB\nABCD", 1.0f);
    Check(Near(lines.width, 32.0f) && Near(lines.height, 18.0f), "two lines: the longest's width, 10 + 8 high",
          std::to_string(lines.width) + " x " + std::to_string(lines.height));
    gl::TextSize empty = gl::MeasureString("", 3.0f);
    Check(Near(empty.width, 0.0f) && Near(empty.height, 24.0f), "an empty string is one line high",
          std::to_string(empty.width) + " x " + std::to_string(empty.height));
}

// --- Frame reports

void TestReports()
{
    gl::FramePeriod period;
    period.frames = 300;
    period.timedFrames = 300;
    period.frameMilliseconds = 300 * 16.5;
    period.longestFrameMilliseconds = 33.4;
    period.cpuMilliseconds = 300 * 4.25;
    period.longestCpuMilliseconds = 9.5;
    period.draws = 300 * 120;
    period.pushBufferWaits = 30;
    period.pushBufferWaitCycles = static_cast<uint64_t>(gl::CPU_CYCLES_PER_MILLISECOND * 150.0);
    period.stagingWaits = 60;
    period.stagingWaitCycles = static_cast<uint64_t>(gl::CPU_CYCLES_PER_MILLISECOND * 300.0);
    gl::FrameReport report = gl::MakeFrameReport(period, 5.0, 40u * 1024 * 1024, 9u * 1024 * 1024 + 512 * 1024, 12u * 1024 * 1024);
    Check(Near(report.framesPerSecond, 60.0f) && Near(report.averageFrameMilliseconds, 16.5f) && Near(report.averageCpuMilliseconds, 4.25f),
          "averages of a period", std::to_string(report.framesPerSecond) + " fps, " + std::to_string(report.averageFrameMilliseconds) + " ms");
    Check(Near(report.drawsPerFrame, 120.0f) && Near(report.pushBufferWaitsPerFrame, 0.1f) && Near(report.pushBufferWaitMilliseconds, 0.5f),
          "draws, waits and wait time a frame", std::to_string(report.pushBufferWaitMilliseconds));
    Check(Near(report.stagingWaitsPerFrame, 0.2f) && Near(report.stagingWaitMilliseconds, 1.0f), "staging waits and their time a frame",
          std::to_string(report.stagingWaitMilliseconds));
    char line[512];
    gl::FormatFrameReport(report, "title", line, sizeof(line));
    const char *expected = "title: 60.0 fps, frame 16.50 ms (longest 33.40), cpu 4.25 ms (longest 9.50), gpu -, 120 draws, push buffer waits 0.1 (0.50 ms), "
                           "staging waits 0.2 (1.00 ms), free memory 40.0 MB, GPU heap 9.5 of 12.0 MB";
    Check(std::strcmp(line, expected) == 0, "the line without GPU times", line);

    period.gpuFrames = 200;
    period.gpuNanoseconds = 200ull * 8250000ull;
    period.longestGpuNanoseconds = 12500000;
    report = gl::MakeFrameReport(period, 5.0, 0, 0, 0);
    gl::FormatFrameReport(report, nullptr, line, sizeof(line));
    bool named = std::strstr(line, "frames: ") == line;
    Check(Near(report.averageGpuMilliseconds, 8.25f) && named && std::strstr(line, ", gpu 8.25 ms (longest 12.50), ") != nullptr,
          "the line with GPU times, named \"frames\" by default", line);

    char cut[16];
    size_t length = gl::FormatFrameReport(report, "title", cut, sizeof(cut));
    Check(length > sizeof(cut) - 1 && std::strlen(cut) == sizeof(cut) - 1, "a short buffer: cut, with the whole length returned", std::to_string(length));

    gl::FrameReport none = gl::MakeFrameReport(gl::FramePeriod{}, 0.0, 0, 0, 0);
    Check(none.framesPerSecond == 0.0f && none.averageCpuMilliseconds == 0.0f, "an empty period gives zeros");
}

// --- Passes

void TestPasses()
{
    gl::FramePeriod period;
    // Names are matched by their text, not by where the text is.
    char floorName[] = "floor";
    int scene = gl::FindPass(period, "scene");
    int floor = gl::FindPass(period, "floor");
    Check(scene == 0 && floor == 1 && gl::FindPass(period, floorName) == 1 && period.passCount == 2, "pass names get entries in order, once each",
          std::to_string(period.passCount));
    Check(gl::FindPass(period, nullptr) == -1, "a pass without a name has no entry");

    // Frame 1: scene 2 ms, floor 3 ms in two parts (1 + 2), 6 ms in all; frame 2: scene 4 ms of 5 ms, no floor.
    const int frameOnePasses[3] = {scene, floor, floor};
    const uint64_t frameOneTimes[3] = {2000000, 1000000, 2000000};
    gl::AddGpuFrame(period, 6000000, frameOnePasses, frameOneTimes, 3);
    const int frameTwoPasses[1] = {scene};
    const uint64_t frameTwoTimes[1] = {4000000};
    gl::AddGpuFrame(period, 5000000, frameTwoPasses, frameTwoTimes, 1);
    period.frames = 2;
    gl::FrameReport report = gl::MakeFrameReport(period, 1.0, 0, 0, 0);
    Check(report.gpuFrames == 2 && Near(report.averageGpuMilliseconds, 5.5f) && Near(report.longestGpuMilliseconds, 6.0f), "the frames' GPU time",
          std::to_string(report.averageGpuMilliseconds));
    Check(report.passCount == 2 && report.passes[0].frames == 2 && Near(report.passes[0].averageMilliseconds, 3.0f) &&
              Near(report.passes[0].longestMilliseconds, 4.0f),
          "a pass averages over the frames it ran in", std::to_string(report.passes[0].averageMilliseconds));
    Check(report.passes[1].frames == 1 && Near(report.passes[1].averageMilliseconds, 3.0f) && std::strcmp(report.passes[1].name, "floor") == 0,
          "a pass that came twice in a frame is summed", std::to_string(report.passes[1].averageMilliseconds));
    Check(Near(report.averageUntimedGpuMilliseconds, 1.0f), "untimed: the frame's time outside its passes (1 ms, then 1 ms)",
          std::to_string(report.averageUntimedGpuMilliseconds));

    char line[512];
    gl::FormatFrameReport(report, "title", line, sizeof(line));
    Check(std::strstr(line, ", gpu 5.50 ms (longest 6.00; scene 3.00, floor 3.00, untimed 1.00), ") != nullptr, "the passes on the report's line",
          line);

    gl::FramePeriod next = gl::KeepPassNames(period);
    Check(next.passCount == 2 && next.gpuFrames == 0 && next.passes[1].frames == 0 && std::strcmp(next.passes[1].name, "floor") == 0,
          "the next period keeps the names, not the sums");
    const int nextPasses[1] = {floor};
    const uint64_t nextTimes[1] = {1500000};
    gl::AddGpuFrame(next, 2000000, nextPasses, nextTimes, 1);
    report = gl::MakeFrameReport(next, 1.0, 0, 0, 0);
    gl::FormatFrameReport(report, "title", line, sizeof(line));
    Check(std::strstr(line, ", gpu 2.00 ms (longest 2.00; floor 1.50, untimed 0.50), ") != nullptr, "a pass that did not run is left off the line", line);

    gl::FramePeriod full;
    char nameStorage[gl::MAX_FRAME_PASSES + 1][8];
    int last = 0;
    for (int index = 0; index <= gl::MAX_FRAME_PASSES; index++) {
        std::snprintf(nameStorage[index], sizeof(nameStorage[index]), "p%d", index);
        last = gl::FindPass(full, nameStorage[index]);
    }
    Check(full.passCount == gl::MAX_FRAME_PASSES && last == -1, "names past MAX_FRAME_PASSES have no entry", std::to_string(full.passCount));
    const int overlapping[2] = {0, -1};
    const uint64_t overlappingTimes[2] = {3000000, 9000000};
    gl::AddGpuFrame(full, 2000000, overlapping, overlappingTimes, 2);
    report = gl::MakeFrameReport(full, 1.0, 0, 0, 0);
    Check(Near(report.averageUntimedGpuMilliseconds, 0.0f) && report.passes[0].frames == 1,
          "passes without an entry are untimed; untimed never goes below 0", std::to_string(report.averageUntimedGpuMilliseconds));

    gl::FramePeriod noPasses;
    noPasses.gpuFrames = 1;
    noPasses.gpuNanoseconds = 4000000;
    noPasses.longestGpuNanoseconds = 4000000;
    report = gl::MakeFrameReport(noPasses, 1.0, 0, 0, 0);
    gl::FormatFrameReport(report, "title", line, sizeof(line));
    Check(std::strstr(line, ", gpu 4.00 ms (longest 4.00), ") != nullptr, "without passes the line is as before", line);
}

}  // namespace

int main()
{
    TestFontTexels();
    TestLayout();
    TestMeasure();
    TestReports();
    TestPasses();
    std::printf("gl_text_statistics_host: done, %d passed, %d failed\n", passes, failures);
    return failures;
}
