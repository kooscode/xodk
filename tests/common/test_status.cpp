// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The tests' status screen (test_status.hpp): the test's progress kept under a lock by the functions the test calls,
// and a thread that draws it with xodk::debug::screen four times a second, redrawing only the rows that changed.

#include "test_status.hpp"

#include <SDL3/SDL.h>
#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <xodk.hpp>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace tests::status {

namespace {

namespace screen = xodk::debug::screen;
namespace video = xodk::graphics::video;
namespace gpu = xodk::graphics::gpu;
using Clock = std::chrono::steady_clock;

// The screen's layout in pixels, for the debug screen's 8 x 16 font with a pixel between characters and lines.
constexpr int MARGIN = 25;
constexpr int CHARACTER_ADVANCE = 9;
constexpr int LINE_ADVANCE = 17;
constexpr int VERDICT_SCALE = 4;
constexpr int VERDICT_Y = 100;
constexpr int LOG_Y = 180;
// The rows DrawOverFrame copies onto the GPU's frames: the name, the counts and the verdict.
constexpr int TOP_ROWS_HEIGHT = LOG_Y - 4;
// The log's rows end above the debug screen's last line, where printing would start a new page.
constexpr int LOG_ROWS = 15;
constexpr int HEADER_ROWS = 5;

// The colours (0xRRGGBB).
constexpr uint32_t WHITE = 0xFFFFFF;
constexpr uint32_t GREY = 0xB0B0B0;
constexpr uint32_t GREEN = 0x40FF40;
constexpr uint32_t RED = 0xFF4040;
constexpr uint32_t YELLOW = 0xFFD040;
constexpr uint32_t LIGHT_BLUE = 0xA0B0FF;

// How often the thread looks at the progress, and after how many looks it redraws every row (something else may have
// drawn over them: a window's surface copied to the screen).
constexpr auto DRAW_INTERVAL = std::chrono::milliseconds(250);
constexpr int FULL_REDRAW_TICKS = 4;

// A line of the log.
struct LogLine {
    Verdict verdict;
    std::string text;
};

// The test's progress, written by the test's calls and read by the drawing thread, under progressLock.
struct Progress {
    std::string testName;
    int groupCount = 0;
    int group = 0;
    std::string groupName;
    std::string detail;
    Clock::time_point startTime;
    Clock::time_point groupStartTime;
    Clock::time_point finishTime;
    int passed = 0;
    int failed = 0;
    int deviations = 0;
    int skipped = 0;
    bool finished = false;
    std::deque<LogLine> log;
    // The failed checks' lines, shown in place of the log once the test is done.
    std::vector<std::string> failures;
};

std::mutex progressLock;
Progress progress;
// Whether the test lets the status draw, and whether the screen must be blanked before the next drawing (both under
// progressLock).
bool paused = false;
bool blankFirst = true;
// Where the status shows (set by Start).
Display shownOn = Display::DEBUG_SCREEN;
// Held while the thread draws, so Pause returns only once no drawing is under way.
std::mutex drawingLock;

// --- Text of the rows

uint32_t ColorOf(Verdict verdict)
{
    switch (verdict) {
    case Verdict::PASS:
        return GREEN;
    case Verdict::FAIL:
        return RED;
    case Verdict::DEVIATION:
        return YELLOW;
    case Verdict::SKIP:
        return LIGHT_BLUE;
    default:
        return GREY;
    }
}

// A row of the screen: its text, colour and scale at a height.
struct Row {
    int y = 0;
    int scale = 1;
    uint32_t color = WHITE;
    std::string text;

    bool operator==(const Row &) const = default;
};

long SecondsBetween(Clock::time_point start, Clock::time_point end)
{
    return static_cast<long>(std::chrono::duration_cast<std::chrono::seconds>(end - start).count());
}

// The large line: RUNNING while the test runs, then the verdict.
Row VerdictRow(const Progress &shown)
{
    Row row{VERDICT_Y, VERDICT_SCALE, YELLOW, "RUNNING"};
    if (!shown.finished)
        return row;
    char text[64];
    if (shown.failed == 0) {
        std::snprintf(text, sizeof(text), "PASSED %d", shown.passed);
        row.color = GREEN;
    } else {
        std::snprintf(text, sizeof(text), "FAILED %d of %d", shown.failed, shown.passed + shown.failed + shown.deviations);
        row.color = RED;
    }
    row.text = text;
    return row;
}

// Every row of the screen for the progress shown, at the time now.
std::vector<Row> RowsOf(const Progress &shown, Clock::time_point now)
{
    std::vector<Row> rows;
    rows.push_back({MARGIN, 1, WHITE, "XODK test  " + shown.testName});

    char text[256];
    if (shown.finished) {
        std::snprintf(text, sizeof(text), "> %s: finished in %ld s", shown.testName.c_str(), SecondsBetween(shown.startTime, shown.finishTime));
        rows.push_back({MARGIN + LINE_ADVANCE, 1, WHITE, text});
    } else {
        std::string current = shown.groupName.empty() ? "starting" : shown.groupName;
        if (shown.groupCount > 0)
            current += " " + std::to_string(shown.group) + "/" + std::to_string(std::max(shown.groupCount, shown.group));
        std::snprintf(text, sizeof(text), "> %s: %s - Running (%ld s)", shown.testName.c_str(), current.c_str(), SecondsBetween(shown.groupStartTime, now));
        rows.push_back({MARGIN + LINE_ADVANCE, 1, YELLOW, text});
    }
    rows.push_back({MARGIN + 2 * LINE_ADVANCE, 1, GREY, shown.finished || shown.detail.empty() ? "" : "  " + shown.detail});

    long seconds = SecondsBetween(shown.startTime, shown.finished ? shown.finishTime : now);
    int length = std::snprintf(text, sizeof(text), "passed %d   failed %d", shown.passed, shown.failed);
    if (shown.deviations > 0)
        length += std::snprintf(text + length, sizeof(text) - length, "   xemu deviations %d", shown.deviations);
    if (shown.skipped > 0)
        length += std::snprintf(text + length, sizeof(text) - length, "   skipped %d", shown.skipped);
    std::snprintf(text + length, sizeof(text) - length, "   time %ld s", seconds);
    rows.push_back({MARGIN + 3 * LINE_ADVANCE, 1, shown.failed > 0 ? RED : WHITE, text});
    rows.push_back(VerdictRow(shown));

    std::vector<Row> log;
    if (shown.finished && !shown.failures.empty()) {
        log.push_back({0, 1, WHITE, "Failed checks:"});
        for (const std::string &failure : shown.failures)
            log.push_back({0, 1, RED, failure});
    } else {
        for (const LogLine &line : shown.log)
            log.push_back({0, 1, ColorOf(line.verdict), line.text});
    }
    for (int index = 0; index < LOG_ROWS; index++) {
        Row row = index < static_cast<int>(log.size()) ? log[static_cast<size_t>(index)] : Row{};
        row.y = LOG_Y + index * LINE_ADVANCE;
        rows.push_back(row);
    }
    return rows;
}

// --- Drawing

// The rows as they were last drawn, the screen they were drawn on, and a count of the drawings that changed a row.
std::vector<Row> drawnRows;
uint8_t *drawnFramebuffer = nullptr;
video::VideoMode drawnMode{};
uint32_t drawingCount = 0;

// Draws row, cut or padded with spaces to the screen's width, so it covers what was there.
void DrawRow(const Row &row, int screenWidth)
{
    size_t characters = static_cast<size_t>((screenWidth - 3 * MARGIN) / (CHARACTER_ADVANCE * row.scale));
    std::string text = row.text.substr(0, characters);
    text.resize(characters, ' ');
    screen::SetTextScale(row.scale);
    screen::SetTextColor(row.color);
    screen::MoveCursor(MARGIN, row.y);
    screen::Print("%s", text.c_str());
}

// Draws the rows that differ from the ones on screen, or every row; blanks the screen first when blank is set or the
// mode changed.
void Draw(const std::vector<Row> &rows, bool everyRow, bool blank)
{
    video::VideoMode mode = video::GetMode();
    uint8_t *framebuffer = video::GetFramebuffer();
    if (framebuffer == nullptr || mode.width == 0)
        return;
    bool newScreen = framebuffer != drawnFramebuffer || mode.width != drawnMode.width || mode.height != drawnMode.height
                     || mode.bitsPerPixel != drawnMode.bitsPerPixel;
    if (newScreen || blank) {
        // Stopping the GPU (the last SDL renderer destroyed) turns the video output off: a blank turns it back on.
        if (blank)
            video::SetOutputEnabled(true);
        screen::Clear();
        drawnRows.clear();
    }
    drawnFramebuffer = framebuffer;
    drawnMode = mode;
    for (size_t index = 0; index < rows.size(); index++) {
        bool same = index < drawnRows.size() && drawnRows[index] == rows[index];
        if (!same)
            drawingCount++;
        if (!everyRow && same)
            continue;
        DrawRow(rows[index], mode.width);
    }
    drawnRows = rows;
    screen::SetTextScale(1);
    screen::SetTextColor(WHITE);
}

// Draws the progress as it is now, unless the status is paused: every row or those that changed.
void DrawNow(bool everyRow)
{
    std::lock_guard drawing(drawingLock);
    std::vector<Row> rows;
    bool blank = false;
    bool finished = false;
    {
        std::lock_guard locked(progressLock);
        if (paused)
            return;
        rows = RowsOf(progress, Clock::now());
        blank = blankFirst;
        blankFirst = false;
        finished = progress.finished;
    }
    // The GPU's frames on the display (a new OpenGL context shows them) give way to the debug screen until Finish.
    if (shownOn == Display::OVER_GPU && !finished && gpu::GetFrontBuffer() != nullptr)
        gpu::ShowDebugScreen();
    Draw(rows, everyRow, blank);
}

// The drawing thread: four times a second, the rows of the progress then.
void DrawContinuously()
{
    for (int tick = 0;; tick++) {
        std::this_thread::sleep_for(DRAW_INTERVAL);
        DrawNow(tick % FULL_REDRAW_TICKS == 0);
    }
}

// --- Lines from the test

// line without the "testName: " it starts with and without what follows its first line.
std::string ShownTextOf(std::string_view line, const std::string &testName)
{
    if (line.starts_with(testName) && line.substr(testName.size()).starts_with(": "))
        line.remove_prefix(testName.size() + 2);
    size_t end = line.find_first_of("\r\n");
    if (end != std::string_view::npos)
        line = line.substr(0, end);
    return std::string(line);
}

// Counts and keeps a line, under progressLock.
void CountLocked(Verdict verdict, std::string_view line)
{
    constexpr size_t MAXIMUM_FAILURES_KEPT = LOG_ROWS - 1;
    std::string text = ShownTextOf(line, progress.testName);
    switch (verdict) {
    case Verdict::PASS:
        progress.passed++;
        break;
    case Verdict::FAIL:
        progress.failed++;
        if (progress.failures.size() < MAXIMUM_FAILURES_KEPT)
            progress.failures.push_back(text);
        break;
    case Verdict::DEVIATION:
        progress.deviations++;
        break;
    case Verdict::SKIP:
        progress.skipped++;
        break;
    case Verdict::INFO:
        break;
    }
    progress.log.push_back({verdict, std::move(text)});
    while (progress.log.size() > LOG_ROWS)
        progress.log.pop_front();
}

std::string FormatArguments(const char *format, va_list arguments)
{
    va_list copy;
    va_copy(copy, arguments);
    int length = std::vsnprintf(nullptr, 0, format, copy);
    va_end(copy);
    if (length <= 0)
        return {};
    std::string text(static_cast<size_t>(length) + 1, '\0');
    std::vsnprintf(text.data(), text.size(), format, arguments);
    text.resize(static_cast<size_t>(length));
    return text;
}

}  // namespace

void Start(const char *testName, int groupCount, Display display)
{
    // Which SDK the test was built with, for the run's log.
    std::printf("%s: built with XODK %s\n", testName, xodk::GetVersion());
    shownOn = display;
    if (display != Display::SDL_RENDERER && video::GetMode().width == 0)
        static_cast<void>(video::SetMode(640, 480, 32, video::DEFAULT_REFRESH_HZ));
    {
        std::lock_guard locked(progressLock);
        progress.testName = testName;
        progress.groupCount = groupCount;
        progress.startTime = Clock::now();
        progress.groupStartTime = progress.startTime;
    }
    if (display != Display::SDL_RENDERER)
        std::thread(DrawContinuously).detach();
}

void Begin(const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    std::string name = FormatArguments(format, arguments);
    va_end(arguments);
    std::lock_guard locked(progressLock);
    progress.group++;
    progress.groupName = std::move(name);
    progress.detail.clear();
    progress.groupStartTime = Clock::now();
}

void SetDetail(const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    std::string detail = FormatArguments(format, arguments);
    va_end(arguments);
    std::lock_guard locked(progressLock);
    progress.detail = std::move(detail);
}

void Report(Verdict verdict, const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    std::string line = FormatArguments(format, arguments);
    va_end(arguments);
    std::fwrite(line.data(), 1, line.size(), stdout);
    std::lock_guard locked(progressLock);
    CountLocked(verdict, line);
}

void Count(Verdict verdict, const char *line)
{
    std::lock_guard locked(progressLock);
    CountLocked(verdict, line);
}

void Pause()
{
    std::lock_guard drawing(drawingLock);
    std::lock_guard locked(progressLock);
    paused = true;
}

void Resume()
{
    {
        std::lock_guard locked(progressLock);
        if (!paused)
            return;
        paused = false;
        blankFirst = true;
    }
    DrawNow(true);
}

void Finish()
{
    std::lock_guard drawing(drawingLock);
    {
        std::lock_guard locked(progressLock);
        progress.finished = true;
        progress.finishTime = Clock::now();
    }
    if (shownOn == Display::OVER_GPU && gpu::GetBackBuffer() != nullptr)
        gpu::ShowFrontBuffer();
}

void DrawOverFrame()
{
    // The top rows as last read from the debug screen (reading it is slow: it is write-combined), and the drawing then.
    static std::vector<uint32_t> topRows;
    static uint32_t topRowsDrawing = 0;
    {
        std::lock_guard locked(progressLock);
        if (!progress.finished)
            return;
    }
    uint32_t *back = gpu::GetBackBuffer();
    video::VideoMode mode = video::GetMode();
    if (back == nullptr || mode.bitsPerPixel != 32 || static_cast<uint32_t>(mode.width) != gpu::GetFramebufferWidth())
        return;
    auto width = static_cast<size_t>(mode.width);
    {
        std::lock_guard drawing(drawingLock);
        const uint8_t *framebuffer = video::GetFramebuffer();
        if (framebuffer == nullptr || drawnRows.empty())
            return;
        if (topRows.empty() || topRowsDrawing != drawingCount) {
            topRows.resize(width * TOP_ROWS_HEIGHT);
            std::memcpy(topRows.data(), framebuffer, topRows.size() * sizeof(uint32_t));
            topRowsDrawing = drawingCount;
        }
    }
    gpu::WaitForIdle();
    auto *line = reinterpret_cast<uint8_t *>(back);
    for (int y = 0; y < TOP_ROWS_HEIGHT; y++) {
        std::memcpy(line, &topRows[static_cast<size_t>(y) * width], width * sizeof(uint32_t));
        line += gpu::GetFramebufferPitch();
    }
    video::FlushFramebuffer();
}

void RenderOverFrame(SDL_Renderer *renderer)
{
    constexpr float LINE_HEIGHT = 10.0f;
    constexpr float VERDICT_SCALE_FACTOR = 3.0f;
    constexpr float STRIP_HEIGHT = 2 * LINE_HEIGHT + 8 * VERDICT_SCALE_FACTOR + 12.0f;
    std::vector<Row> rows;
    {
        std::lock_guard locked(progressLock);
        if (!progress.finished)
            return;
        rows = RowsOf(progress, Clock::now());
    }
    Uint8 red = 0;
    Uint8 green = 0;
    Uint8 blue = 0;
    Uint8 alpha = 0;
    float scaleX = 1.0f;
    float scaleY = 1.0f;
    SDL_BlendMode blendMode = SDL_BLENDMODE_NONE;
    static_cast<void>(SDL_GetRenderDrawColor(renderer, &red, &green, &blue, &alpha));
    static_cast<void>(SDL_GetRenderScale(renderer, &scaleX, &scaleY));
    static_cast<void>(SDL_GetRenderDrawBlendMode(renderer, &blendMode));
    int width = 0;
    int height = 0;
    static_cast<void>(SDL_GetCurrentRenderOutputSize(renderer, &width, &height));

    static_cast<void>(SDL_SetRenderScale(renderer, 1.0f, 1.0f));
    static_cast<void>(SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE));
    static_cast<void>(SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255));
    SDL_FRect strip{0.0f, 0.0f, static_cast<float>(width), STRIP_HEIGHT};
    static_cast<void>(SDL_RenderFillRect(renderer, &strip));
    // The name and the counts (rows 0 and 3 of the screen), then the verdict (row 4), larger.
    const Row *lines[] = {&rows[0], &rows[3]};
    float y = 4.0f;
    for (const Row *row : lines) {
        static_cast<void>(SDL_SetRenderDrawColor(renderer, static_cast<Uint8>(row->color >> 16), static_cast<Uint8>(row->color >> 8),
                                                 static_cast<Uint8>(row->color), 255));
        static_cast<void>(SDL_RenderDebugText(renderer, 8.0f, y, row->text.c_str()));
        y += LINE_HEIGHT;
    }
    const Row &verdict = rows[4];
    static_cast<void>(SDL_SetRenderDrawColor(renderer, static_cast<Uint8>(verdict.color >> 16), static_cast<Uint8>(verdict.color >> 8),
                                             static_cast<Uint8>(verdict.color), 255));
    static_cast<void>(SDL_SetRenderScale(renderer, VERDICT_SCALE_FACTOR, VERDICT_SCALE_FACTOR));
    static_cast<void>(SDL_RenderDebugText(renderer, 8.0f / VERDICT_SCALE_FACTOR, (y + 2.0f) / VERDICT_SCALE_FACTOR, verdict.text.c_str()));

    static_cast<void>(SDL_SetRenderScale(renderer, scaleX, scaleY));
    static_cast<void>(SDL_SetRenderDrawBlendMode(renderer, blendMode));
    static_cast<void>(SDL_SetRenderDrawColor(renderer, red, green, blue, alpha));
}

}  // namespace tests::status
