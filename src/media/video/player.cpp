// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Video playback (<xodk/media/video.hpp>): opening a video, playing it full screen with its sound, and the frame by
// frame calls with their sound. Play runs on the calling thread, in one loop:
//
//   - the sound is decoded and written ahead of where the APU plays it (sound_track.h);
//   - the next picture is decoded, and its time on the sound's clock worked out: its time from the first picture, plus
//     how much later the first picture's time stamp is than the earliest of the two streams' first stamps (the earlier
//     stream starts first, the later one after silence or a held clock);
//   - a picture more than a frame late (and not one of MAX_SKIPPED_IN_A_ROW skipped before it) is skipped; any other is
//     drawn into the back buffer at once, from the GPU memory the decoder wrote it into (the renderer is the decoder's
//     PictureStorageProvider while Play runs);
//   - the frame is queued (gpu::FinishFrame) half a refresh before the picture's time, so it goes on the screen at the
//     vertical blank nearest that time; while it waits the loop keeps the sound written and asks shouldStop and
//     control;
//   - a seek control asks for moves the stream and the decoder (Seek), decodes the first picture there, starts a new
//     voice with the sound from that picture's time on (the sound before it dropped, or silence written when the sound
//     starts later), and the clock again from that picture's time, so picture and sound line up at once.
//
// Without sound the processor's clock stands in for the sound's. Reading the file (for either stream) is counted apart
// from decoding the picture and the sound.
//
// Frame by frame, StartSound plays the sound on the same kind of track, kept written ahead by NextFrame and
// GetSoundSeconds, whose clock is the title's: Rewind starts the sound again from the start, and a seek starts it again
// at the first picture NextFrame decodes there, as Play's seeks do.

#include <xodk/media/video.hpp>

#include "media/video/audio_decoder.h"
#include "media/video/picture_renderer.h"
#include "media/video/program_stream.h"
#include "media/video/sound_track.h"
#include "media/video/video_decoder.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <memory>
#include <new>
#include <xodk/debug/output.hpp>
#include <xodk/graphics/gpu.hpp>
#include <xodk/graphics/video.hpp>
#include <xodk/profile/profile.hpp>
#include <thread>
#include <vector>

namespace xodk::media::video {

namespace gpu = xodk::graphics::gpu;

struct Video {
    ProgramStream stream;
    std::unique_ptr<VideoDecoder> decoder;
    AudioDecoder audio;
    PictureRenderer renderer;
    Information information{};
    // The frame by frame calls' sound (StartSound), its picture offset (as Play's), and after a seek, whether it waits
    // for NextFrame's first picture there to start again, and the time asked for, which the clock says until then.
    SoundTrack frameSound;
    double framePictureOffset = 0.0;
    bool frameSoundWaitsForPicture = false;
    double frameSoundSeekSeconds = 0.0;
};

namespace {

using Clock = std::chrono::steady_clock;

double SecondsBetween(Clock::time_point start, Clock::time_point end)
{
    return std::chrono::duration<double>(end - start).count();
}

double MillisecondsSince(Clock::time_point start)
{
    return SecondsBetween(start, Clock::now()) * 1000.0;
}

}  // namespace

// --- Describing results

const char *DescribeOpenResult(OpenResult result)
{
    switch (result) {
    case OpenResult::SUCCESS:
        return "opened";
    case OpenResult::CANNOT_OPEN:
        return "the file cannot be opened";
    case OpenResult::NOT_A_PROGRAM_STREAM:
        return "not an MPEG program stream (.mpg)";
    case OpenResult::NO_VIDEO:
        return "no MPEG-1 or MPEG-2 video in the file";
    case OpenResult::MPEG2_NOT_SUPPORTED:
        return "uses MPEG-2 the player does not decode (4:2:2 or 4:4:4 chroma, scalable video, or AC-3, DTS or LPCM sound)";
    case OpenResult::OUT_OF_MEMORY:
        return "out of memory";
    }
    return "unknown result";
}

const char *DescribeAudioCodec(AudioCodec codec)
{
    switch (codec) {
    case AudioCodec::NONE:
        return "no sound";
    case AudioCodec::MP1:
        return "MP1";
    case AudioCodec::MP2:
        return "MP2";
    case AudioCodec::MP3:
        return "MP3";
    }
    return "unknown codec";
}

const char *DescribeVideoCodec(VideoCodec codec)
{
    switch (codec) {
    case VideoCodec::MPEG1:
        return "MPEG-1";
    case VideoCodec::MPEG2:
        return "MPEG-2";
    }
    return "unknown codec";
}

const char *DescribePlayResult(PlayResult result)
{
    switch (result) {
    case PlayResult::ENDED:
        return "played to the end";
    case PlayResult::STOPPED:
        return "stopped";
    case PlayResult::NO_DISPLAY:
        return "the GPU could not be started";
    case PlayResult::OUT_OF_MEMORY:
        return "out of GPU memory for the pictures";
    }
    return "unknown result";
}

// --- Opening and closing

OpenResult Open(const char *path, Video **video)
{
    if (video == nullptr)
        return OpenResult::CANNOT_OPEN;
    *video = nullptr;
    try {
        auto opened = std::make_unique<Video>();
        OpenResult result = opened->stream.Open(path);
        if (result == OpenResult::MPEG2_NOT_SUPPORTED)
            debug::output::Print("video: %s: not played: %s\n", path, opened->stream.GetUnsupportedReason());
        if (result != OpenResult::SUCCESS)
            return result;
        opened->decoder = CreateMPEGVideoDecoder(opened->stream);
        if (opened->decoder == nullptr)
            return OpenResult::NO_VIDEO;
        const AudioFormat &sound = opened->stream.GetAudioFormat();
        opened->information = Information{opened->decoder->GetWidth(),
                                          opened->decoder->GetHeight(),
                                          opened->decoder->GetFramesPerSecond(),
                                          opened->decoder->GetPixelAspectRatio(),
                                          opened->stream.GetDurationSeconds(),
                                          sound.codec,
                                          sound.sampleRate,
                                          sound.channels,
                                          opened->decoder->GetCodec(),
                                          opened->decoder->IsInterlaced()};
        *video = opened.release();
        return OpenResult::SUCCESS;
    } catch (const std::bad_alloc &) {
        return OpenResult::OUT_OF_MEMORY;
    }
}

void Close(Video *video)
{
    delete video;
}

Information GetInformation(const Video &video)
{
    return video.information;
}

VideoDecoder &GetDecoder(Video &video)
{
    return *video.decoder;
}

PictureRenderer &GetRenderer(Video &video)
{
    return video.renderer;
}

// --- Frame by frame

bool NextFrame(Video &video, Frame *frame)
{
    XODK_PROFILE_SCOPE("video: decode picture");
    bool decoded = false;
    try {
        decoded = video.decoder->Decode(frame, nullptr);
    } catch (const std::bad_alloc &) {
        decoded = false;
    }
    if (decoded && video.frameSoundWaitsForPicture) {
        // The first picture after a seek: the sound starts again at its time.
        video.frameSoundWaitsForPicture = false;
        const bool wasPaused = video.frameSound.IsPaused();
        video.frameSound.Align(frame->time);
        video.frameSound.Feed();
        video.frameSound.StartClock(frame->time + video.framePictureOffset);
        if (wasPaused)
            video.frameSound.Pause();
    }
    video.frameSound.Feed();
    return decoded;
}

namespace {

// Starts the frame by frame sound again from the video's start, paused when it was (the stream is at its start).
void RestartFrameSound(Video &video)
{
    const bool wasPaused = video.frameSound.IsPaused();
    video.frameSoundWaitsForPicture = false;
    if (!video.frameSound.Restart())
        return;
    video.framePictureOffset = video.frameSound.WriteLeadingSilence(video.stream);
    video.frameSound.Feed();
    video.frameSound.StartClock(0.0);
    if (wasPaused)
        video.frameSound.Pause();
}

}  // namespace

void Rewind(Video &video)
{
    video.stream.Rewind();
    video.decoder->Rewind();
    video.audio.Rewind();
    if (video.frameSound.IsOpen())
        RestartFrameSound(video);
}

bool Seek(Video &video, double seconds)
{
    const double target = std::clamp(seconds, 0.0, video.information.durationSeconds);
    if (target <= 0.0) {
        Rewind(video);
        return true;
    }
    double landed = 0.0;
    if (!video.stream.SeekToTime(target, &landed)) {
        Rewind(video);
        return false;
    }
    video.decoder->Resynchronize(landed);
    video.audio.Rewind();
    if (video.frameSound.IsOpen()) {
        const bool wasPaused = video.frameSound.IsPaused();
        if (video.frameSound.Restart()) {
            video.frameSoundWaitsForPicture = true;
            video.frameSoundSeekSeconds = target;
            if (wasPaused)
                video.frameSound.Pause();
        }
    }
    return true;
}

// --- Sound, frame by frame

const char *DescribeSoundResult(SoundResult result)
{
    switch (result) {
    case SoundResult::STARTED:
        return "started";
    case SoundResult::NO_SOUND:
        return "the video has no sound the player decodes";
    case SoundResult::NO_VOICE:
        return "no APU voice or memory for the sound";
    }
    return "unknown result";
}

SoundResult StartSound(Video &video, float volume)
{
    StopSound(video);
    if (video.information.audioCodec == AudioCodec::NONE)
        return SoundResult::NO_SOUND;
    video.stream.Rewind();
    video.decoder->Rewind();
    video.audio.Rewind();
    if (!video.frameSound.Open(video.stream, video.audio, video.information.sampleRate, volume))
        return SoundResult::NO_VOICE;
    video.framePictureOffset = video.frameSound.WriteLeadingSilence(video.stream);
    video.frameSound.Feed();
    video.frameSound.StartClock(0.0);
    return SoundResult::STARTED;
}

void StopSound(Video &video)
{
    video.frameSound.Close();
    video.frameSoundWaitsForPicture = false;
}

void PauseSound(Video &video, bool paused)
{
    if (paused)
        video.frameSound.Pause();
    else
        video.frameSound.Resume();
}

double GetSoundSeconds(Video &video)
{
    if (!video.frameSound.IsOpen())
        return 0.0;
    if (video.frameSoundWaitsForPicture)
        return video.frameSoundSeekSeconds;
    video.frameSound.Feed();
    return video.frameSound.Now() - video.framePictureOffset;
}

bool DrawFrame(Video &video, const Frame &frame, const Rectangle &target)
{
    XODK_PROFILE_SCOPE("video: draw picture");
    if (!video.renderer.Upload(frame, -1))
        return false;
    PictureArea source{0.0f, 0.0f, static_cast<float>(frame.width), static_cast<float>(frame.height)};
    video.renderer.Draw(source, target, gpu::GetFramebufferWidth(), gpu::GetFramebufferHeight());
    return true;
}

// --- Playing

namespace {

// A picture later than this many frames is skipped, though never more than MAX_SKIPPED_IN_A_ROW in a row.
constexpr double SKIP_LATENESS_FRAMES = 1.0;
constexpr uint32_t MAX_SKIPPED_IN_A_ROW = 4;

// How long the loop waits for a back buffer, or for the sound to finish (beyond the sound written ahead), before it
// gives up on it.
constexpr double BACK_BUFFER_TIMEOUT_SECONDS = 2.0;
constexpr double DRAIN_SECONDS = 1.75;

// The speed lines' interval, and the span the drift is averaged over at the start and the end.
constexpr double LOG_INTERVAL_SECONDS = 5.0;
constexpr double DRIFT_WINDOW_SECONDS = 60.0;

// The refresh rate assumed when the video mode does not say.
constexpr int DEFAULT_REFRESH_HZ = 60;

// The time a loop step took, and its share of the speed line.
struct Totals {
    uint32_t frames = 0;
    double decode = 0.0;
    double longestDecode = 0.0;
    uint32_t uploads = 0;
    double upload = 0.0;
    uint32_t presents = 0;
    double present = 0.0;
    double sound = 0.0;
    double read = 0.0;
    uint32_t shown = 0;
    uint32_t skipped = 0;
    double drift = 0.0;
    double longestDrift = -1.0e9;
    double earliestDrift = 1.0e9;

    void AddDrift(double milliseconds)
    {
        drift += milliseconds;
        longestDrift = std::max(longestDrift, milliseconds);
        earliestDrift = std::min(earliestDrift, milliseconds);
    }
};

double Average(double total, uint32_t count)
{
    return count == 0 ? 0.0 : total / count;
}

void LogTotals(const char *what, double seconds, const Totals &totals, uint32_t gaps)
{
    char line[256];
    std::snprintf(line, sizeof(line),
                  "video: %s %.1f s: %lu shown, %lu skipped, %.1f fps; decode %.2f ms (longest %.2f), upload %.2f ms, present %.2f ms, "
                  "sound %.2f ms, read %.2f ms; drift %+.1f ms (%+.1f to %+.1f); sound gaps %lu\n",
                  what, seconds, static_cast<unsigned long>(totals.shown), static_cast<unsigned long>(totals.skipped),
                  seconds > 0.0 ? totals.shown / seconds : 0.0, Average(totals.decode, totals.frames), totals.longestDecode,
                  Average(totals.upload, totals.uploads), Average(totals.present, totals.presents), Average(totals.sound, totals.frames),
                  Average(totals.read, totals.frames),
                  Average(totals.drift, totals.shown), totals.shown > 0 ? totals.earliestDrift : 0.0, totals.shown > 0 ? totals.longestDrift : 0.0,
                  static_cast<unsigned long>(gaps));
    debug::output::Print("%s", line);
}

// Where the picture goes on the screen, and which part of it, for fit.
void FitPicture(const Information &information, Fit fit, uint32_t screenWidth, uint32_t screenHeight, PictureArea *source, Rectangle *target)
{
    const float width = static_cast<float>(information.width);
    const float height = static_cast<float>(information.height);
    *source = PictureArea{0.0f, 0.0f, width, height};
    *target = Rectangle{0, 0, static_cast<int>(screenWidth), static_cast<int>(screenHeight)};
    if (fit == Fit::STRETCH || width <= 0.0f || height <= 0.0f)
        return;
    const double aspect = information.pixelAspectRatio > 0.0 ? information.pixelAspectRatio : 1.0;
    const double pictureShape = width * aspect / height;
    const double screenShape = static_cast<double>(screenWidth) / screenHeight;
    if (fit == Fit::LETTERBOX) {
        if (pictureShape > screenShape) {
            target->height = static_cast<int>(screenWidth / pictureShape + 0.5);
            target->y = (static_cast<int>(screenHeight) - target->height) / 2;
        } else {
            target->width = static_cast<int>(screenHeight * pictureShape + 0.5);
            target->x = (static_cast<int>(screenWidth) - target->width) / 2;
        }
        return;
    }
    if (pictureShape > screenShape) {
        source->width = static_cast<float>(width * screenShape / pictureShape);
        source->x = (width - source->width) / 2.0f;
    } else {
        source->height = static_cast<float>(height * pictureShape / screenShape);
        source->y = (height - source->height) / 2.0f;
    }
}

// Fills the screen black around target (all of it when target is empty).
void FillAround(const Rectangle &target, uint32_t screenWidth, uint32_t screenHeight)
{
    constexpr uint32_t BLACK = 0xFF000000;
    const int width = static_cast<int>(screenWidth);
    const int height = static_cast<int>(screenHeight);
    if (target.width <= 0 || target.height <= 0) {
        gpu::Fill(0, 0, width, height, BLACK);
        return;
    }
    if (target.y > 0)
        gpu::Fill(0, 0, width, target.y, BLACK);
    if (target.y + target.height < height)
        gpu::Fill(0, target.y + target.height, width, height - target.y - target.height, BLACK);
    if (target.x > 0)
        gpu::Fill(0, target.y, target.x, target.height, BLACK);
    if (target.x + target.width < width)
        gpu::Fill(target.x + target.width, target.y, width - target.x - target.width, target.height, BLACK);
}

// One Play: the video, its sound, the clock and the counts.
class Playback {
public:
    Playback(Video &video, const PlayOptions &options) : video(video), options(options) {}

    // Starts the GPU, plays, and leaves the screen black and the GPU as it was.
    PlayResult Run(PlayStatistics &statistics);

private:
    // The playing itself (Run's middle): ENDED at the end, or how it stopped.
    PlayResult PlayFrames();
    // The end: the last picture (due at lastPictureTime) stays up for its frame and the sound plays out; STOPPED when
    // the callbacks interrupted it.
    PlayResult PlayOut(double lastPictureTime);
    // Moves to seekTarget, decodes the first picture there into frame and starts the sound and the clock again at its
    // time; false when there is no picture there (the end).
    [[nodiscard]] bool SeekTo(Frame *frame, int *storage);
    // Makes frame (in the renderer's set storage, or copied into one when it is -1) the picture to draw, draws it and
    // queues it at due; ENDED when it went on (or a back buffer never came free), or how it stopped.
    PlayResult ShowPicture(const Frame &frame, int storage, const PictureArea &source, const Rectangle &target, double due);
    // The clock: seconds of the sound played (or of the processor's clock without sound) since the start, on the
    // pictures' due times.
    double Now();
    // Asks shouldStop and control: true when they asked to stop or to seek (stopRequested or seekRequested says which).
    [[nodiscard]] bool Interrupted();
    // Keeps the sound written ahead, counting its time.
    void FeedSound();
    // Decodes the next picture (into frame, storage the renderer's set it is in), counting its time.
    [[nodiscard]] bool DecodePicture(Frame *frame, int *storage);
    // The milliseconds of file reading since the last call, which the step just timed spent inside it.
    [[nodiscard]] double TakeReadingMilliseconds();
    // Waits until the clock reaches time, writing sound and asking the callbacks about every millisecond; false when
    // they interrupted it.
    [[nodiscard]] bool WaitUntil(double time);
    // Fills every colour buffer black and shows them.
    void ShowBlack();
    void Log(bool final);
    void Finish(PlayStatistics &statistics);

    Video &video;
    const PlayOptions &options;
    // The sound and the clock (started at 0, and at a seek's first picture's due time).
    SoundTrack track;
    bool withSound = false;
    // When the playing (or the last seek) started, for the counts.
    Clock::time_point start;
    // How much later the first picture's time stamp is than the earliest of the two streams' first stamps.
    double pictureOffset = 0.0;
    // The time of the picture on the screen (seconds from the first picture), and what the callbacks asked for.
    double positionSeconds = 0.0;
    bool stopRequested = false;
    bool seekRequested = false;
    double seekTarget = 0.0;
    Clock::time_point seekAsked;
    uint32_t seeks = 0;
    double longestSeek = 0.0;
    double screenRefresh = 1.0 / DEFAULT_REFRESH_HZ;
    double framePeriod = 1.0 / 30.0;
    Totals totals;
    Totals interval;
    double lastLogTime = 0.0;
    uint32_t screenWidth = 0;
    uint32_t screenHeight = 0;
    // Each shown picture's drift (milliseconds) and time, for the first and last minute's averages.
    std::vector<float> drifts;
    std::vector<float> driftTimes;
    // The program stream's reading time when it was last taken.
    std::chrono::steady_clock::duration readingTaken{};
};

double Playback::TakeReadingMilliseconds()
{
    const auto reading = video.stream.GetReadingTime();
    const double milliseconds = std::chrono::duration<double, std::milli>(reading - readingTaken).count();
    readingTaken = reading;
    return milliseconds;
}

bool Playback::DecodePicture(Frame *frame, int *storage)
{
    XODK_PROFILE_SCOPE("video: decode picture");
    static_cast<void>(TakeReadingMilliseconds());
    auto started = Clock::now();
    bool decoded = false;
    try {
        decoded = video.decoder->Decode(frame, storage);
    } catch (const std::bad_alloc &) {
        decoded = false;
    }
    const double read = TakeReadingMilliseconds();
    const double spent = MillisecondsSince(started) - read;
    totals.decode += spent;
    interval.decode += spent;
    totals.read += read;
    interval.read += read;
    totals.longestDecode = std::max(totals.longestDecode, spent);
    interval.longestDecode = std::max(interval.longestDecode, spent);
    if (decoded) {
        totals.frames++;
        interval.frames++;
    }
    return decoded;
}

double Playback::Now()
{
    return track.Now();
}

bool Playback::Interrupted()
{
    if (options.shouldStop != nullptr && options.shouldStop(options.context)) {
        stopRequested = true;
        return true;
    }
    if (options.control == nullptr)
        return false;
    const PlayCommand command = options.control(PlayPosition{positionSeconds, video.information.durationSeconds}, options.context);
    switch (command.action) {
    case PlayAction::CONTINUE:
        return false;
    case PlayAction::STOP:
        stopRequested = true;
        return true;
    case PlayAction::SEEK_TO:
        seekTarget = command.seconds;
        break;
    case PlayAction::SEEK_BY:
        seekTarget = positionSeconds + command.seconds;
        break;
    }
    seekRequested = true;
    seekAsked = Clock::now();
    return true;
}

void Playback::FeedSound()
{
    if (!withSound)
        return;
    XODK_PROFILE_SCOPE("video: sound");
    static_cast<void>(TakeReadingMilliseconds());
    auto started = Clock::now();
    track.Feed();
    const double read = TakeReadingMilliseconds();
    const double spent = MillisecondsSince(started) - read;
    totals.sound += spent;
    interval.sound += spent;
    totals.read += read;
    interval.read += read;
}

bool Playback::WaitUntil(double time)
{
    while (Now() < time) {
        if (Interrupted())
            return false;
        FeedSound();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

void Playback::ShowBlack()
{
    for (int buffer = 0; buffer < gpu::GetFramebufferCount(); buffer++) {
        gpu::Fill(0, 0, static_cast<int>(screenWidth), static_cast<int>(screenHeight), 0xFF000000);
        auto waited = Clock::now();
        while (!gpu::detail::FinishEngineFrame() && SecondsBetween(waited, Clock::now()) < BACK_BUFFER_TIMEOUT_SECONDS)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

void Playback::Log(bool final)
{
    if (!options.logStatistics)
        return;
    double now = SecondsBetween(start, Clock::now());
    if (final) {
        LogTotals("played", now, totals, withSound ? track.GetOutput().GetGapCount() : 0);
        return;
    }
    if (now - lastLogTime < LOG_INTERVAL_SECONDS)
        return;
    LogTotals("last", now - lastLogTime, interval, withSound ? track.GetOutput().GetGapCount() : 0);
    interval = Totals{};
    lastLogTime = now;
}

PlayResult Playback::Run(PlayStatistics &statistics)
{
    // Play has the sound to itself: the frame by frame sound stops.
    StopSound(video);
    if (graphics::video::GetMode().width == 0 && !graphics::video::SetMode(640, 480, 32, graphics::video::DEFAULT_REFRESH_HZ))
        return PlayResult::NO_DISPLAY;
    // A title that started the GPU with gpu::Initialize owns it alone: Play then draws with it without a hold of its own.
    if (options.keepPicture)
        gpu::KeepPictureUntilNextFrame();
    gpu::InitializeResult acquired = gpu::Acquire();
    bool held = acquired == gpu::InitializeResult::SUCCESS;
    if (!held && acquired != gpu::InitializeResult::ALREADY_RUNNING)
        return PlayResult::NO_DISPLAY;
    screenWidth = gpu::GetFramebufferWidth();
    screenHeight = gpu::GetFramebufferHeight();
    int refreshHz = graphics::video::GetMode().refreshHz;
    screenRefresh = 1.0 / (refreshHz > 0 ? refreshHz : DEFAULT_REFRESH_HZ);
    framePeriod = video.information.framesPerSecond > 0.0 ? 1.0 / video.information.framesPerSecond : framePeriod;
    gpu::TargetBackBuffer();
    // Each frame fills the whole screen (the picture and the bars around it), so a kept picture needs no black first.
    if (!options.keepPicture) {
        ShowBlack();
        gpu::ShowFrontBuffer();
    }

    PlayResult result = PlayResult::OUT_OF_MEMORY;
    try {
        result = PlayFrames();
    } catch (const std::bad_alloc &) {
        result = PlayResult::OUT_OF_MEMORY;
    }
    Finish(statistics);
    track.Close();
    video.stream.SetAudioKept(false);
    video.decoder->SetStorageProvider(nullptr);
    ShowBlack();
    gpu::WaitForIdle();
    video.renderer.Free();
    if (held)
        gpu::Release();
    return result;
}

PlayResult Playback::PlayFrames()
{
    // From the start, with or without sound; the decoder writes the pictures into the renderer's textures.
    video.stream.Rewind();
    video.decoder->Rewind();
    video.decoder->SetStorageProvider(&video.renderer);
    readingTaken = video.stream.GetReadingTime();
    withSound = options.sound && track.Open(video.stream, video.audio, video.information.sampleRate, options.volume);
    // The later stream waits: the sound with silence written before it, the picture by its time.
    pictureOffset = track.WriteLeadingSilence(video.stream);
    PictureArea source{};
    Rectangle target{};
    FitPicture(video.information, options.fit, screenWidth, screenHeight, &source, &target);
    try {
        if (video.information.durationSeconds > 0.0) {
            auto expected = static_cast<size_t>((video.information.durationSeconds + 1.0) * video.information.framesPerSecond);
            drifts.reserve(expected);
            driftTimes.reserve(expected);
        }
    } catch (const std::bad_alloc &) {
        // The drift is then averaged over the pictures there is room for.
    }

    // The first picture and sound are decoded during the lead-in.
    auto leadIn = Clock::now();
    Frame frame{};
    int storage = -1;
    bool haveFrame = DecodePicture(&frame, &storage);
    interval = Totals{};
    FeedSound();
    while (MillisecondsSince(leadIn) < options.leadInMilliseconds) {
        if (Interrupted() && stopRequested)
            return PlayResult::STOPPED;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    start = Clock::now();
    track.StartClock(0.0);

    // A seek the callbacks ask for interrupts the step it came in (a wait, the end) and is made at the loop's top.
    uint32_t skippedInARow = 0;
    double lastPictureTime = 0.0;
    for (;;) {
        if (seekRequested) {
            if (!SeekTo(&frame, &storage))
                return PlayResult::ENDED;
            haveFrame = true;
            skippedInARow = 0;
        }
        if (!haveFrame) {
            const PlayResult ended = PlayOut(lastPictureTime);
            if (ended == PlayResult::STOPPED && seekRequested)
                continue;
            return ended;
        }
        const double due = frame.time + pictureOffset;
        lastPictureTime = due;
        const double lateness = Now() - due;
        if (lateness > SKIP_LATENESS_FRAMES * framePeriod && skippedInARow < MAX_SKIPPED_IN_A_ROW) {
            skippedInARow++;
            totals.skipped++;
            interval.skipped++;
        } else {
            skippedInARow = 0;
            const PlayResult shown = ShowPicture(frame, storage, source, target, due);
            if (shown == PlayResult::STOPPED && seekRequested)
                continue;
            if (shown != PlayResult::ENDED)
                return shown;
            positionSeconds = frame.time;
        }
        if (Interrupted()) {
            if (stopRequested)
                return PlayResult::STOPPED;
            continue;
        }
        FeedSound();
        Log(false);

        haveFrame = DecodePicture(&frame, &storage);
    }
}

PlayResult Playback::PlayOut(double lastPictureTime)
{
    if (!WaitUntil(lastPictureTime + framePeriod))
        return PlayResult::STOPPED;
    auto draining = Clock::now();
    while (withSound && track.GetOutput().GetQueuedFrames() > 0 && SecondsBetween(draining, Clock::now()) < DRAIN_SECONDS) {
        if (Interrupted())
            return PlayResult::STOPPED;
        FeedSound();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return PlayResult::ENDED;
}

bool Playback::SeekTo(Frame *frame, int *storage)
{
    seekRequested = false;
    const double asked = std::clamp(seekTarget, 0.0, video.information.durationSeconds);
    if (withSound)
        withSound = track.Restart();
    if (!Seek(video, asked) || !DecodePicture(frame, storage))
        return false;
    if (withSound)
        track.Align(frame->time);
    // The clock starts again at the picture's time: the processor's, or the sound's once it is written ahead.
    FeedSound();
    start = Clock::now();
    track.StartClock(frame->time + pictureOffset);
    positionSeconds = frame->time;
    const double spent = MillisecondsSince(seekAsked);
    seeks++;
    longestSeek = std::max(longestSeek, spent);
    char line[96];
    std::snprintf(line, sizeof(line), "video: seek to %.1f s: the picture at %.2f s after %.0f ms\n", asked, frame->time, spent);
    debug::output::Print("%s", line);
    return true;
}

PlayResult Playback::ShowPicture(const Frame &frame, int storage, const PictureArea &source, const Rectangle &target, double due)
{
    auto uploadStarted = Clock::now();
    profile::BeginScope("video: draw picture");
    if (!video.renderer.Upload(frame, storage)) {
        profile::EndScope("video: draw picture");
        return PlayResult::OUT_OF_MEMORY;
    }
    double uploaded = MillisecondsSince(uploadStarted);
    totals.upload += uploaded;
    interval.upload += uploaded;
    totals.uploads++;
    interval.uploads++;

    auto drawStarted = Clock::now();
    FillAround(target, screenWidth, screenHeight);
    video.renderer.Draw(source, target, screenWidth, screenHeight);
    profile::EndScope("video: draw picture");
    double drawn = MillisecondsSince(drawStarted);
    if (!WaitUntil(due - screenRefresh / 2.0))
        return PlayResult::STOPPED;
    auto queueStarted = Clock::now();
    bool queued = false;
    profile::BeginWait("swap");
    while (!(queued = gpu::detail::FinishEngineFrame()) && SecondsBetween(queueStarted, Clock::now()) < BACK_BUFFER_TIMEOUT_SECONDS) {
        FeedSound();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    profile::EndWait("swap");
    // A picture shown is the player's frame, as a swap is a title's.
    profile::EndFrame();
    double presented = drawn + MillisecondsSince(queueStarted);
    totals.present += presented;
    interval.present += presented;
    totals.presents++;
    interval.presents++;
    if (!queued)
        return PlayResult::ENDED;
    // Shown at the next vertical blank: on average half a refresh after it was queued.
    double drift = (Now() + screenRefresh / 2.0 - due) * 1000.0;
    totals.shown++;
    interval.shown++;
    totals.AddDrift(drift);
    interval.AddDrift(drift);
    if (drifts.size() < drifts.capacity() && driftTimes.size() < driftTimes.capacity()) {
        drifts.push_back(static_cast<float>(drift));
        driftTimes.push_back(static_cast<float>(due));
    }
    return PlayResult::ENDED;
}

void Playback::Finish(PlayStatistics &statistics)
{
    const double played = SecondsBetween(start, Clock::now());
    Log(true);
    statistics.framesDecoded = totals.frames;
    statistics.framesShown = totals.shown;
    statistics.framesSkipped = totals.skipped;
    statistics.averageDecodeMilliseconds = Average(totals.decode, totals.frames);
    statistics.longestDecodeMilliseconds = totals.longestDecode;
    statistics.averageUploadMilliseconds = Average(totals.upload, totals.uploads);
    statistics.averagePresentMilliseconds = Average(totals.present, totals.presents);
    statistics.averageSoundMilliseconds = Average(totals.sound, totals.frames);
    statistics.averageReadMilliseconds = Average(totals.read, totals.frames);
    statistics.playedSeconds = played;
    statistics.framesPerSecond = played > 0.0 ? totals.shown / played : 0.0;
    statistics.averageDriftMilliseconds = Average(totals.drift, totals.shown);
    statistics.longestDriftMilliseconds = totals.shown > 0 ? totals.longestDrift : 0.0;
    statistics.earliestDriftMilliseconds = totals.shown > 0 ? totals.earliestDrift : 0.0;
    statistics.soundPlayed = withSound;
    statistics.soundGaps = withSound ? track.GetOutput().GetGapCount() : 0;
    statistics.soundClockRate = withSound && played > 0.0 && seeks == 0 ? track.GetOutput().GetClockSeconds() / played : 0.0;
    statistics.seeks = seeks;
    statistics.longestSeekMilliseconds = longestSeek;

    // The first and last minute's averages (a third of a shorter video each).
    if (!driftTimes.empty()) {
        const double first = driftTimes.front();
        const double last = driftTimes.back();
        const double window = std::min(DRIFT_WINDOW_SECONDS, (last - first) / 3.0);
        double early = 0.0;
        double late = 0.0;
        uint32_t earlyCount = 0;
        uint32_t lateCount = 0;
        for (size_t index = 0; index < driftTimes.size(); index++) {
            if (driftTimes[index] <= first + window) {
                early += drifts[index];
                earlyCount++;
            }
            if (driftTimes[index] >= last - window) {
                late += drifts[index];
                lateCount++;
            }
        }
        statistics.firstMinuteDriftMilliseconds = Average(early, earlyCount);
        statistics.lastMinuteDriftMilliseconds = Average(late, lateCount);
    }
    if (options.logStatistics) {
        char line[192];
        std::snprintf(line, sizeof(line), "video: drift first %+.1f ms, last %+.1f ms; sound clock %.4f s a second\n", statistics.firstMinuteDriftMilliseconds,
                      statistics.lastMinuteDriftMilliseconds, statistics.soundClockRate);
        debug::output::Print("%s", line);
    }
}

}  // namespace

PlayResult Play(Video &video, const PlayOptions &options, PlayStatistics *statistics)
{
    PlayStatistics counted;
    PlayResult result = PlayResult::OUT_OF_MEMORY;
    try {
        Playback playback(video, options);
        result = playback.Run(counted);
    } catch (const std::bad_alloc &) {
        result = PlayResult::OUT_OF_MEMORY;
    }
    if (statistics != nullptr)
        *statistics = counted;
    return result;
}

}  // namespace xodk::media::video
