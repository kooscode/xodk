// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The profiler's recorder (<xodk/profile/profile.hpp>): starting and stopping, spans, marks and counters from two
// threads, the SDK's frame and swap events, what a probe costs with recording on and off. Each check prints
// "profile: PASS ..." or "profile: FAIL ...", then "profile: done, N passed, M failed". Afterwards the title keeps
// drawing frames with a span, a counter and a mark a second in each, recording off, for `xodk profile capture` to
// start and read (tests/profile/run_capture.py does it in xemu); "profile: ready" says it is drawing.

#include <GL/gl.h>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <malloc.h>
#include <thread>
#include <xodk.hpp>

#include "test_status.hpp"

namespace status = tests::status;
namespace profile = xodk::profile;
using namespace xodk::graphics;
using Clock = std::chrono::steady_clock;

namespace {

int passed = 0;
int failed = 0;

void Report(bool ok, const char *check, const char *detail = "")
{
    if (ok)
        passed++;
    else
        failed++;
    status::Report(ok ? status::Verdict::PASS : status::Verdict::FAIL, "profile: %s %s (%s)\n", ok ? "PASS" : "FAIL", check, detail);
}

// Makes the compiler treat memory as used, so that it keeps an allocation and its free (it may drop a pair whose memory
// nothing reads).
void Keep(void *memory)
{
    asm volatile("" : : "r"(memory) : "memory");
}

// Keeps the processor busy for a while, standing in for a title's work.
void Work(std::chrono::microseconds duration)
{
    Clock::time_point start = Clock::now();
    while (Clock::now() - start < duration) {
        // Busy.
    }
}

// Ten small quads from client arrays, blending turned on and off between them (a state group sent again each draw, as
// the draw records should show).
void DrawScene()
{
    XODK_PROFILE_SCOPE("scene");
    static const float corners[8] = {-0.05f, -0.05f, 0.05f, -0.05f, 0.05f, 0.05f, -0.05f, 0.05f};
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(2, GL_FLOAT, 0, corners);
    for (int quad = 0; quad < 10; quad++) {
        glLoadIdentity();
        glTranslatef(-0.9f + 0.2f * static_cast<float>(quad), 0.0f, 0.0f);
        if (quad % 2 == 0)
            glEnable(GL_BLEND);
        else
            glDisable(GL_BLEND);
        glColor4f(1.0f, 0.5f, 0.2f, 0.8f);
        glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
    }
    glDisable(GL_BLEND);
    glDisableClientState(GL_VERTEX_ARRAY);
}

// Reads 16 KB of the title's own XBE through the C library, with a seek: the file layer records the open, the reads,
// the seek. Returns the bytes read.
size_t ReadOwnFile()
{
    XODK_PROFILE_SCOPE("load");
    FILE *file = std::fopen("D:\\default.xbe", "rb");
    if (file == nullptr)
        return 0;
    static char data[16 * 1024];
    size_t read = std::fread(data, 1, sizeof(data) / 2, file);
    std::fseek(file, 64 * 1024, SEEK_SET);
    read += std::fread(data, 1, sizeof(data) / 2, file);
    std::fclose(file);
    return read;
}

// One frame: a span of work, a counter, the clear, a scene of draws and the swap (the SDK adds the frame and the swap's
// wait); once a second, a read of a file.
void Frame(gl::FrameStatistics *statistics, int frame)
{
    gl::BeginFrame(statistics);
    {
        XODK_PROFILE_COUNTER_SCOPE("simulate");
        Work(std::chrono::microseconds(2000));
    }
    {
        // A span name built at run time (KeepName) and a value attached to the span (SetValue).
        char runtimeName[32];
        std::snprintf(runtimeName, sizeof(runtimeName), "phase %d", frame % 2);
        profile::Scope phase(profile::KeepName(runtimeName));
        phase.SetValue(frame + 1);
        Work(std::chrono::microseconds(100));
    }
    profile::Count("frame number", frame);
    if (frame % 60 == 30) {
        profile::Mark("a second", frame);
        static_cast<void>(ReadOwnFile());
    }
    gl::BeginPass(statistics, "clear");
    glClearColor(0.1f, 0.2f, 0.3f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    gl::EndPass(statistics);
    gl::BeginPass(statistics, "scene");
    DrawScene();
    gl::EndPass(statistics);
    gl::EndFrame(statistics);
    gl::SwapBuffers();
}

// The cycles a pair of probes costs, recording or not.
double CyclesPerScopePair()
{
    constexpr int PAIRS = 10000;
    uint64_t start = __builtin_ia32_rdtsc();
    for (int pair = 0; pair < PAIRS; pair++) {
        profile::BeginScope("probe cost");
        profile::EndScope("probe cost");
    }
    return static_cast<double>(__builtin_ia32_rdtsc() - start) / PAIRS;
}

}  // namespace

int main()
{
    profile::NameThread("main");
    if (!video::SetMode(640, 480, 32, video::DEFAULT_REFRESH_HZ))
        return 1;
    gl::Context *context = gl::CreateContext(gl::ContextAttributes{});
    if (context == nullptr || !gl::MakeCurrent(context))
        return 1;
    status::Start("profile", 7, status::Display::OVER_GPU);
    gl::FrameStatistics *statistics = gl::CreateFrameStatistics({.reportSeconds = 60.0f, .printToDebugOutput = false});

    status::Begin("starting");
    Report(!profile::IsRecording() && profile::GetStatistics().events == 0, "off until started");
    double offCycles = CyclesPerScopePair();
    profile::StartResult started = profile::Start();
    Report(started == profile::StartResult::SUCCESS && profile::IsRecording(), "Start", profile::DescribeStartResult(started));
    Report(profile::Start() == profile::StartResult::ALREADY_RECORDING, "Start again: already recording");

    status::Begin("recording");
    double onCycles = CyclesPerScopePair();
    uint64_t beforeFrames = profile::GetStatistics().events;
    std::atomic<bool> stop{false};
    std::atomic<int> steps{0};
    std::thread worker([&stop, &steps] {
        profile::NameThread("worker");
        while (!stop.load()) {
            XODK_PROFILE_SCOPE("worker step");
            Work(std::chrono::microseconds(500));
            steps++;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });
    constexpr int FRAMES = 60;
    for (int frame = 0; frame < FRAMES; frame++)
        Frame(statistics, frame);
    stop = true;
    worker.join();
    profile::Statistics recorded = profile::GetStatistics();
    char detail[160];
    std::snprintf(detail, sizeof(detail), "%llu frames, %llu events (%llu before the frames), %d worker steps",
                  static_cast<unsigned long long>(recorded.frames), static_cast<unsigned long long>(recorded.events),
                  static_cast<unsigned long long>(beforeFrames), steps.load());
    // Each frame: its span (2), counter, the swap's wait (2), the frame, free memory and GPU heap counters; each worker
    // step its span (2).
    uint64_t least = beforeFrames + FRAMES * 8ull + static_cast<uint64_t>(steps.load()) * 2;
    Report(recorded.frames == FRAMES && recorded.events >= least && recorded.overwritten == 0, "frames and events from two threads", detail);
    {
        // What each part of an event costs, for the recorder's tuning.
        constexpr int TIMES = 10000;
        std::atomic<uint32_t> counter{0};
        uint64_t sink = 0;
        uint64_t start = __builtin_ia32_rdtsc();
        for (int time = 0; time < TIMES; time++)
            sink += __builtin_ia32_rdtsc();
        uint64_t clockCycles = __builtin_ia32_rdtsc() - start;
        start = __builtin_ia32_rdtsc();
        for (int time = 0; time < TIMES; time++)
            sink += counter.fetch_add(1, std::memory_order_relaxed);
        uint64_t lockedCycles = __builtin_ia32_rdtsc() - start;
        status::Report(status::Verdict::INFO, "profile: parts of an event: the clock %.0f, the locked add %.0f cycles (%u)\n",
                       static_cast<double>(clockCycles) / TIMES, static_cast<double>(lockedCycles) / TIMES, static_cast<unsigned>(sink & 1));
    }
    std::snprintf(detail, sizeof(detail), "%.0f cycles a span recording, %.0f off", onCycles, offCycles);
    status::Report(status::Verdict::INFO, "profile: probe cost: %s\n", detail);
    Report(onCycles < 2000.0 && offCycles < onCycles, "a span costs a few cycles recording and less off", detail);

    status::Begin("draws");
    profile::Stop();
    profile::Settings settings;
    settings.draws = true;
    Report(profile::Start(settings) == profile::StartResult::SUCCESS, "Start with draws recorded");
    uint64_t beforeDraws = profile::GetStatistics().events;
    Frame(statistics, FRAMES);
    uint64_t drawEvents = profile::GetStatistics().events - beforeDraws;
    std::snprintf(detail, sizeof(detail), "%llu events for a frame of 10 draws", static_cast<unsigned long long>(drawEvents));
    // Four events a draw and its pipeline record, besides the frame's own (and the first draw's combiner set-up and
    // sampling records).
    Report(drawEvents >= 50 + 8, "each draw recorded with its parts and pipeline", detail);
    {
        // A glBegin/glEnd batch goes the immediate path, which the GL's own passes draw with too.
        uint64_t before = profile::GetStatistics().events;
        glBegin(GL_TRIANGLES);
        glVertex2f(-0.1f, -0.1f);
        glVertex2f(0.1f, -0.1f);
        glVertex2f(0.0f, 0.1f);
        glEnd();
        uint64_t immediateEvents = profile::GetStatistics().events - before;
        std::snprintf(detail, sizeof(detail), "%llu events", static_cast<unsigned long long>(immediateEvents));
        Report(immediateEvents == 6, "a glBegin/glEnd draw recorded with its pipeline and push buffer position", detail);
    }
    {
        // What recording draws adds to a draw: the scene's 10 draws timed 20 times with draws recorded, then without.
        auto timeScenes = [] {
            uint64_t start = __builtin_ia32_rdtsc();
            for (int time = 0; time < 20; time++)
                DrawScene();
            return static_cast<double>(__builtin_ia32_rdtsc() - start) / 200.0;
        };
        double recordedCycles = timeScenes();
        profile::Stop();
        Report(profile::Start() == profile::StartResult::SUCCESS, "Start without draws");
        double plainCycles = timeScenes();
        glFinish();
        status::Report(status::Verdict::INFO, "profile: a draw: %.0f cycles with draws recorded, %.0f without\n", recordedCycles, plainCycles);
    }
    {
        // Draws every second frame (Settings::drawFrameInterval): the first and third frames record their 10 draws,
        // the frame between them only its span.
        profile::Stop();
        profile::Settings sparse;
        sparse.draws = true;
        sparse.drawFrameInterval = 2;
        Report(profile::Start(sparse) == profile::StartResult::SUCCESS, "Start with draws in every second frame");
        uint64_t beforeFirst = profile::GetStatistics().events;
        DrawScene();
        uint64_t firstDrawEvents = profile::GetStatistics().events - beforeFirst;
        profile::EndFrame();
        uint64_t beforeSecond = profile::GetStatistics().events;
        DrawScene();
        uint64_t secondDrawEvents = profile::GetStatistics().events - beforeSecond;
        profile::EndFrame();
        uint64_t beforeThird = profile::GetStatistics().events;
        DrawScene();
        uint64_t thirdDrawEvents = profile::GetStatistics().events - beforeThird;
        std::snprintf(detail, sizeof(detail), "%llu, %llu and %llu events",
                      static_cast<unsigned long long>(firstDrawEvents), static_cast<unsigned long long>(secondDrawEvents),
                      static_cast<unsigned long long>(thirdDrawEvents));
        Report(firstDrawEvents >= 40 && secondDrawEvents <= 4 && thirdDrawEvents >= 40,
               "draws recorded in every second frame", detail);
        profile::Stop();
    }

    status::Begin("frame capture");
    profile::Stop();
    settings.captureFrame = true;
    Report(profile::Start(settings) == profile::StartResult::SUCCESS, "Start with a frame captured");
    // The frame after the first swap is captured; its draws' reports are read at a later swap, once the GPU drew it.
    for (int frame = 0; frame < 8; frame++)
        Frame(statistics, FRAMES + frame);
    std::snprintf(detail, sizeof(detail), "%llu draws measured on the GPU", static_cast<unsigned long long>(profile::GetStatistics().gpuDraws));
    Report(profile::GetStatistics().gpuDraws == 10, "one frame's 10 draws measured on the GPU", detail);

    status::Begin("resources");
    // A texture and a buffer that stay for the rest of the run, for the PC's capture to find in its snapshot.
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    static uint32_t texels[64 * 64] = {};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    glBindTexture(GL_TEXTURE_2D, 0);
    GLuint buffer = 0;
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, 4096, nullptr, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    profile::Stop();
    Report(profile::Start() == profile::StartResult::SUCCESS, "Start for a snapshot");
    Frame(statistics, FRAMES);
    uint64_t beforeSnapshot = profile::GetStatistics().events;
    profile::Snapshot();
    Frame(statistics, FRAMES + 1);
    uint64_t snapshotEvents = profile::GetStatistics().events - beforeSnapshot;
    Frame(statistics, FRAMES + 2);
    uint64_t frameEvents = profile::GetStatistics().events - beforeSnapshot - snapshotEvents;
    std::snprintf(detail, sizeof(detail), "%llu events in the snapshot's frame, %llu in the next", static_cast<unsigned long long>(snapshotEvents),
                  static_cast<unsigned long long>(frameEvents));
    {
        // The heap counter each frame records: mallinfo walks the heap's free blocks.
        uint64_t start = __builtin_ia32_rdtsc();
        size_t used = mallinfo().uordblks;
        status::Report(status::Verdict::INFO, "profile: the heap counter: %.0f cycles (%u KB used)\n",
                       static_cast<double>(__builtin_ia32_rdtsc() - start), static_cast<unsigned>(used / 1024));
    }
    // The texture, the buffer, the staging ring and the framebuffers at least: two events each and the list's own.
    Report(snapshotEvents >= frameEvents + 9, "a snapshot records the resources", detail);

    status::Begin("files");
    profile::Stop();
    Report(profile::Start() == profile::StartResult::SUCCESS, "Start for files");
    uint64_t beforeFiles = profile::GetStatistics().events;
    size_t read = ReadOwnFile();
    uint64_t fileEvents = profile::GetStatistics().events - beforeFiles;
    std::snprintf(detail, sizeof(detail), "%llu events for an open, reads, a seek and a close (%u bytes read)",
                  static_cast<unsigned long long>(fileEvents), static_cast<unsigned>(read));
    // The span (2), the open (2), at least two reads and the seek (2 each).
    Report(read == 16 * 1024 && fileEvents >= 10, "file calls recorded", detail);
    {
        // What the file layer adds while recording: the same reads with recording off and on.
        auto timeReads = [] {
            uint64_t start = __builtin_ia32_rdtsc();
            for (int time = 0; time < 10; time++)
                static_cast<void>(ReadOwnFile());
            return static_cast<double>(__builtin_ia32_rdtsc() - start) / 10.0;
        };
        double recordedCycles = timeReads();
        profile::Stop();
        double plainCycles = timeReads();
        status::Report(status::Verdict::INFO, "profile: a file's open, reads, seek and close: %.0f cycles recorded, %.0f not\n", recordedCycles,
                       plainCycles);
    }

    status::Begin("allocations");
    // Allocations recorded with their stacks: three made, one freed, two outstanding; then those two freed. Other
    // threads may allocate too, so the counts are at least these.
    profile::Settings withAllocations;
    withAllocations.allocations = true;
    Report(profile::Start(withAllocations) == profile::StartResult::SUCCESS, "Start with allocations");
    // Measured before reporting: the reports print through the C library, which allocates buffers of its own.
    profile::Statistics beforeAllocations = profile::GetStatistics();
    auto *first = new uint8_t[1000];
    auto *second = static_cast<uint8_t *>(std::malloc(2000));
    auto *third = static_cast<uint8_t *>(std::realloc(nullptr, 3000));
    Keep(first);
    Keep(second);
    Keep(third);
    delete[] first;
    profile::Statistics afterAllocations = profile::GetStatistics();
    std::free(second);
    std::free(third);
    profile::Statistics afterFrees = profile::GetStatistics();
    std::snprintf(detail, sizeof(detail), "%llu made, %llu outstanding", static_cast<unsigned long long>(afterAllocations.allocations - beforeAllocations.allocations),
                  static_cast<unsigned long long>(afterAllocations.outstandingAllocations - beforeAllocations.outstandingAllocations));
    Report(afterAllocations.allocations - beforeAllocations.allocations >= 3 && afterAllocations.outstandingAllocations - beforeAllocations.outstandingAllocations == 2,
           "allocations recorded, a freed one no longer outstanding", detail);
    Report(afterFrees.outstandingAllocations == beforeAllocations.outstandingAllocations, "freed allocations are no longer outstanding");
    {
        // What a recorded allocation and free cost: the same pairs with recording on and off.
        auto timePairs = [] {
            uint64_t start = __builtin_ia32_rdtsc();
            for (int pair = 0; pair < 100; pair++) {
                void *memory = std::malloc(64);
                Keep(memory);
                std::free(memory);
            }
            return static_cast<double>(__builtin_ia32_rdtsc() - start) / 100.0;
        };
        double recordedCycles = timePairs();
        profile::Stop();
        double plainCycles = timePairs();
        status::Report(status::Verdict::INFO, "profile: a malloc and free: %.0f cycles recorded, %.0f not\n", recordedCycles, plainCycles);
    }

    status::Begin("stopping");
    profile::Stop();
    uint64_t stopped = profile::GetStatistics().events;
    CyclesPerScopePair();
    Frame(statistics, FRAMES);
    Report(!profile::IsRecording() && profile::GetStatistics().events == stopped, "nothing recorded after Stop");

    status::Begin("what-if switches");
    // Each switch changes how the next frame's draws are sent, and restores them afterwards; none leaves a GL error.
    while (glGetError() != GL_NO_ERROR) {
        // An error from earlier checks would be read as the switch's.
    }
    bool switchesClean = true;
    char switchDetail[64] = "all eight switches";
    for (uint32_t mask = 1; mask <= gl::WHAT_IF_BLEND_OFF; mask <<= 1) {
        static_cast<void>(gl::SetWhatIf(mask, 0));
        Frame(statistics, FRAMES);
        GLenum onError = glGetError();
        bool onApplied = gl::GetWhatIf() == mask;
        static_cast<void>(gl::SetWhatIf(0, 0));
        Frame(statistics, FRAMES + 1);
        GLenum offError = glGetError();
        bool offApplied = gl::GetWhatIf() == 0;
        if (switchesClean && (!onApplied || onError != GL_NO_ERROR || !offApplied || offError != GL_NO_ERROR)) {
            switchesClean = false;
            std::snprintf(switchDetail, sizeof(switchDetail), "mask 0x%x: on %d/0x%04x, off %d/0x%04x", mask, onApplied ? 1 : 0,
                          static_cast<unsigned>(onError), offApplied ? 1 : 0, static_cast<unsigned>(offError));
        }
    }
    Report(switchesClean, "each what-if switch applies and restores without a GL error", switchDetail);
    // W7 drops the draws of its call site: a site no draw has keeps them, site 0 drops them all.
    static_cast<void>(gl::SetWhatIf(gl::WHAT_IF_SKIP_DRAWS, 0x7FFF0000u));
    Frame(statistics, FRAMES);
    uint64_t drawsBefore = gl::GetDrawCount();
    Frame(statistics, FRAMES + 1);
    uint64_t unskipped = gl::GetDrawCount() - drawsBefore;
    static_cast<void>(gl::SetWhatIf(gl::WHAT_IF_SKIP_DRAWS, 0));
    Frame(statistics, FRAMES + 2);
    drawsBefore = gl::GetDrawCount();
    Frame(statistics, FRAMES + 3);
    uint64_t skipped = gl::GetDrawCount() - drawsBefore;
    static_cast<void>(gl::SetWhatIf(0, 0));
    Frame(statistics, FRAMES);
    std::snprintf(detail, sizeof(detail), "%llu draws at a site no draw has, %llu with the switch over every draw",
                  static_cast<unsigned long long>(unskipped), static_cast<unsigned long long>(skipped));
    Report(unskipped >= 10 && skipped < unskipped, "W7 drops only the selected call site's draws", detail);

    std::printf("profile: done, %d passed, %d failed\n", passed, failed);
    status::Finish();
    std::printf("profile: ready\n");
    for (int frame = FRAMES + 1;; frame++) {
        Frame(statistics, frame);
        if (frame % 30 == 0) {
            std::printf("profile: log line %d\n", frame);
            std::fflush(stdout);
        }
        status::DrawOverFrame();
        // A slow frame every five seconds: the rolling-buffer trigger's test frame.
        if (frame % 300 == 0)
            Work(std::chrono::milliseconds(100));
    }
}
