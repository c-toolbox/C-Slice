/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "slicenode.h"

#include "ffmpegprobe.h"
#include "slicecaptureoutput.h"
#include "sliceencoder.h"
#include "sliceimageloader.h"
#include "slicevideoloader.h"
#include "slicerenderer.h"
#include "slicewuffs.h"
#include "utils/imagesequenceutils.h"
#include "utils/pathstrings.h"
#include "worksignal.h"

#include <sgct/opengl.h>
#include <sgct/sgct.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <QString>
#include <QtGlobal>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <format>
#include <future>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

constexpr int DefaultReadbackSlotCount = 4;

enum class MappingMode {
    Dome,
    SphereEqr,
    SphereEac,
    Plane,
    Flat
};

enum class ImageErrorBehavior {
    Abort,
    Pause,
    Continue
};

enum class VideoDecodingMode {
    Software,
    Hardware,
    Hybrid
};

enum class SliceInputType {
    Image,
    Video
};

struct EncodingSettings {
    std::string codec = "H264";
    int constantQuality = 23;
    std::string preset = "ultrafast";
    std::string libxTune = "fastdecode";
    std::string nvencTune = "High quality";
    bool nvencHardwareFrames = false;
    int encodingBitDepth = 8;
    std::string codecProfile;
    std::string tileWidth;
    int maxBitrateMBps = 0;
    std::string parameterFile;
    bool useOnlyIframes = false;
    int gopSize = 1;
};

struct SliceJob {
    SliceInputType inputType = SliceInputType::Image;
    std::optional<std::string> config;
    std::string left;
    std::string right;
    std::vector<std::pair<std::string, std::string>> outputs;
    int start = 0;
    int stop = 0;
    int steps = 1;
    int maxEncoderThreads = 16;
    int frameRateNum = 1;
    int frameRateDen = 30;
    int inputFrameRateNum = 30;
    int inputFrameRateDen = 1;
    int imageDelayMs = 0;
    int imageBufferingThreadCount = 16;
    int captureGpuSlots = DefaultReadbackSlotCount;
    int imageSizeWarningPercent = 25;
    bool noEncode = false;
    bool noReadback = false;
    bool upsideDown = false;
    bool warping = false;
    bool blendMask = false;
    bool straightAlpha = false;
    MappingMode mappingMode = MappingMode::Dome;
    double surfaceRadius = 740.0;
    double surfaceFov = 165.0;
    CSlice::StereoMode layerStereoMode = CSlice::StereoMode::None;
    int layerAlpha = 100;
    bool layerRoiEnabled = false;
    glm::vec4 layerRoi = glm::vec4(0.f, 0.f, 1.f, 1.f);
    glm::vec3 layerRotate = glm::vec3(0.f);
    double planeAzimuth = 0.0;
    double planeElevation = 0.0;
    double planeRoll = 0.0;
    double planeDistance = 740.0;
    double planeHorizontal = 0.0;
    double planeVertical = 0.0;
    double planeWidth = 0.0;
    double planeHeight = 0.0;
    std::uint8_t planeAspectRatio = 1;
    int flatWidth = 0;
    // Encoding used for every output that has no per-output override.
    EncodingSettings encoding;
    // Per-output encoding overrides keyed by output identifier (window name or index),
    // given on the command line as "-out-encoding <identifier> <encoding arguments...>".
    std::map<std::string, EncodingSettings> outputEncodings;
    // Container metadata per output identifier, from "-out-metadata <identifier> <key> <value>".
    // "{frames}" in a value is replaced with the number of frames the output will contain.
    std::map<std::string, std::vector<std::pair<std::string, std::string>>> outputMetadata;
    ImageErrorBehavior imageErrorBehavior = ImageErrorBehavior::Abort;
    VideoDecodingMode videoDecodingMode = VideoDecodingMode::Software;
    bool verifyOnly = false;
};

SliceJob job;
std::unique_ptr<CSlice::SliceMediaLoader> sliceLoader;
std::unique_ptr<CSlice::SliceRenderer> SliceRenderer;
std::vector<CSlice::SliceCaptureOutput> windowOutputs;
int currentFrameIndex = 0;
int totalFrames = 1;
int capturedFrames = 0;
int renderedFrames = 0;
int lastReportedLoadedFrames = -1;
int lastReportedRenderedFrames = -1;
double lastProgressReportTime = -1.0;
bool shouldCapture = false;
bool receivedTerminate = false;
// An output could not be opened. The others are still written, but the job has failed.
bool outputMissing = false;
bool externalConnected = false;
std::atomic_bool pauseRequested = false;
bool loaderPauseApplied = false;
double startTime = 0.0;
std::chrono::steady_clock::time_point verificationStartTime;
// Encoding resolved per SGCT window, parallel to windowOutputs.
struct WindowEncoding {
    EncodingSettings settings;
    AVCodecID codec = AV_CODEC_ID_H264;
    bool movie = true;
};
std::vector<WindowEncoding> windowEncodings;
// True when at least one requested output encodes a movie (as opposed to still images).
bool movieOutput = true;
// Wakes the render thread when an image is loaded or an encoder has freed a readback slot.
CSlice::WorkSignal workSignal;
// Whether the loader notifies workSignal, so that the render thread can sleep between frames.
bool loaderSignalsWork = false;
// Frames whose source textures were given back to the loader.
int releasedFrames = 0;
std::vector<CSlice::SliceRenderer::WarpWindowConfig> warpWindowConfigs;

// ---------------------------------------------------------------------------------------
// Diagnostics watchdog. Runs on its own thread so it still reports when the render thread
// is blocked (e.g. inside a blocking encoder pump or a hung network read). It prints:
//   LoadThroughput ...   every ThroughputIntervalSeconds
//   SlowRead/SlowDecode/DecodeFailed ... as queued by the loader workers
//   Stall ... + LoaderState/LoaderSource/LoaderSlot lines when no frame has been
//   rendered for StallSeconds (repeated every StallRepeatSeconds while stalled)
//   ReadTimeout ... when a loader read blocked for ReadTimeoutSeconds was cancelled
// ---------------------------------------------------------------------------------------
namespace diagnostics {

enum class Phase : int {
    Starting,
    WaitingForFrame,
    WaitingForReadbackSlot,
    Capturing,
    Paused,
    Finishing
};

constexpr double ThroughputIntervalSeconds = 10.0;
// Overridable with the CSLICE_STALL_SECONDS environment variable (e.g. for testing).
double StallSeconds = 30.0;
constexpr double StallRepeatSeconds = 60.0;
// Overridable with the CSLICE_READ_TIMEOUT_SECONDS environment variable (0 disables).
double ReadTimeoutSeconds = CSlice::SliceImageLoader::DefaultReadTimeoutSeconds;

std::atomic<int> phase = static_cast<int>(Phase::Starting);
std::atomic<std::int64_t> phaseSinceMs = 0;
std::atomic<int> rendered = 0;
std::atomic<int> captured = 0;
std::atomic<int> current = 0;
std::mutex stopMutex;
std::condition_variable stopSignal;
bool stopRequested = false;
std::thread thread;

std::int64_t nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

const char *phaseName(Phase value)
{
    switch (value) {
    case Phase::Starting: return "starting";
    case Phase::WaitingForFrame: return "waiting for input frame from loader";
    case Phase::WaitingForReadbackSlot: return "waiting for a free readback slot";
    case Phase::Capturing: return "capturing/encoding";
    case Phase::Paused: return "paused";
    case Phase::Finishing: return "finishing";
    }
    return "?";
}

void setPhase(Phase value)
{
    if (phase.exchange(static_cast<int>(value)) != static_cast<int>(value)) {
        phaseSinceMs = nowMs();
    }
}

// One write per line so lines from this thread and the render thread do not interleave.
void printLine(const std::string &line)
{
    std::cout << (line + "\n") << std::flush;
}

void run()
{
    using Clock = std::chrono::steady_clock;
    const Clock::time_point started = Clock::now();
    Clock::time_point lastThroughput = started;
    Clock::time_point lastProgressChange = started;
    Clock::time_point lastStallReport = Clock::time_point::min();
    int lastRendered = -1;
    int renderedAtLastThroughput = rendered.load();

    std::unique_lock lock(stopMutex);
    while (!stopSignal.wait_for(lock, std::chrono::seconds(1), [] { return stopRequested; })) {
        const Clock::time_point now = Clock::now();
        const auto secondsSince = [now](Clock::time_point t) { return std::chrono::duration<double>(now - t).count(); };

        for (const std::string &message : sliceLoader->cancelHungReads(ReadTimeoutSeconds)) {
            printLine(message);
        }
        for (const std::string &message : sliceLoader->takeLogMessages()) {
            printLine(message);
        }

        const int renderedNow = rendered.load();
        if (renderedNow != lastRendered) {
            lastRendered = renderedNow;
            lastProgressChange = now;
            lastStallReport = Clock::time_point::min();
        }

        if (secondsSince(lastThroughput) >= ThroughputIntervalSeconds) {
            const double interval = secondsSince(lastThroughput);
            const std::string loaderReport = sliceLoader->takeThroughputReport();
            printLine(std::format("Throughput rendered {} (+{}) {:.2f} frames/s{}{}",
                renderedNow,
                renderedNow - renderedAtLastThroughput,
                (renderedNow - renderedAtLastThroughput) / interval,
                loaderReport.empty() ? "" : " | ",
                loaderReport));
            renderedAtLastThroughput = renderedNow;
            lastThroughput = now;
        }

        const Phase currentPhase = static_cast<Phase>(phase.load());
        const double stalledFor = secondsSince(lastProgressChange);
        const bool stallReportDue = lastStallReport == Clock::time_point::min() || secondsSince(lastStallReport) >= StallRepeatSeconds;
        if (currentPhase != Phase::Paused && currentPhase != Phase::Finishing && stalledFor >= StallSeconds && stallReportDue) {
            lastStallReport = now;
            printLine(std::format("Stall no rendered frame for {:.0f}s: rendered {} captured {} current frame {} | render thread {} for {:.1f}s",
                stalledFor,
                renderedNow,
                captured.load(),
                current.load(),
                phaseName(currentPhase),
                (nowMs() - phaseSinceMs.load()) / 1000.0));
            for (const std::string &line : sliceLoader->stallDiagnostics()) {
                printLine("Stall " + line);
            }
        }
    }
}

void start()
{
    {
        std::lock_guard lock(stopMutex);
        stopRequested = false;
    }
    bool overrideOk = false;
    const double stallOverride = qEnvironmentVariable("CSLICE_STALL_SECONDS").toDouble(&overrideOk);
    if (overrideOk && stallOverride > 0.0) {
        StallSeconds = stallOverride;
    }
    const double readTimeoutOverride = qEnvironmentVariable("CSLICE_READ_TIMEOUT_SECONDS").toDouble(&overrideOk);
    if (overrideOk && readTimeoutOverride >= 0.0) {
        ReadTimeoutSeconds = readTimeoutOverride;
    }
    printLine(std::format("Diagnostics: throughput every {:.0f}s, stall report after {:.0f}s without a rendered frame, slow read/decode threshold {:.0f} ms, read timeout {:.0f}s x {} attempts",
        ThroughputIntervalSeconds, StallSeconds, CSlice::SliceImageLoader::SlowOperationMs,
        ReadTimeoutSeconds, CSlice::SliceImageLoader::MaxReadAttempts));
    phaseSinceMs = nowMs();
    thread = std::thread(run);
}

void stop()
{
    {
        std::lock_guard lock(stopMutex);
        stopRequested = true;
    }
    stopSignal.notify_all();
    if (thread.joinable()) {
        thread.join();
    }
}

} // namespace diagnostics

bool movieReadbackQueueFull();
int encodedMovieFrameCount();
CSlice::SliceSourceOptions sourceOptions(const std::string &path,
                                                 std::string identifier,
                                                 bool validateSequenceFrames = true);

ImageErrorBehavior imageErrorBehaviorFromString(std::string value)
{
    std::ranges::transform(value, value.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    if (value == "pause") {
        return ImageErrorBehavior::Pause;
    }
    if (value == "continue") {
        return ImageErrorBehavior::Continue;
    }
    return ImageErrorBehavior::Abort;
}

VideoDecodingMode videoDecodingModeFromString(std::string value)
{
    std::ranges::transform(value, value.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    if (value == "hardware") {
        return VideoDecodingMode::Hardware;
    }
    if (value == "hybrid") {
        return VideoDecodingMode::Hybrid;
    }
    return VideoDecodingMode::Software;
}

std::string videoDecodingModeString(VideoDecodingMode mode)
{
    switch (mode) {
        case VideoDecodingMode::Hardware: return "Hardware";
        case VideoDecodingMode::Hybrid: return "Hybrid";
        case VideoDecodingMode::Software:
        default: return "Software";
    }
}

SliceInputType inputTypeFromString(std::string value)
{
    std::ranges::transform(value, value.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    if (value == "video") {
        return SliceInputType::Video;
    }
    return SliceInputType::Image;
}

std::string inputTypeString(SliceInputType inputType)
{
    return inputType == SliceInputType::Video ? "Video" : "Image sequence";
}

void startCommandInputThread()
{
    std::thread([]() {
        std::string command;
        while (std::getline(std::cin, command)) {
            std::ranges::transform(command, command.begin(), [](unsigned char character) {
                return static_cast<char>(std::tolower(character));
            });
            if (command == "pause") {
                pauseRequested = true;
                std::cout << "Paused\n" << std::flush;
            }
            else if (command == "resume") {
                pauseRequested = false;
                std::cout << "Resumed\n" << std::flush;
            }
            else if (command == "abort" || command == "terminate") {
                receivedTerminate = true;
            }
        }
    }).detach();
}

void reportCriticalError(const std::string &message, const std::filesystem::path &path = {})
{
    std::string fullMessage = message;
    if (!path.empty()) {
        fullMessage += std::format(" ({})", CSlice::pathToUtf8(path));
    }

    std::cout << std::format("CriticalError {}", fullMessage);
    std::cout << "\n" << std::flush;
    std::cerr << fullMessage;
    std::cerr << "\n";
}

void reportVerificationProgress(int verifiedFrames, int totalFramesNum, int width, int height, void *userData)
{
    const std::string *identifier = static_cast<const std::string *>(userData);
    const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - verificationStartTime;
    std::cout << std::format("Verified {} {} {} {} {} {:.1f}s\n",
        identifier ? *identifier : std::string("input"),
        verifiedFrames,
        totalFramesNum,
        width,
        height,
        elapsed.count()) << std::flush;
}

std::string normalizedCodecName(std::string value)
{
    std::ranges::transform(value, value.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    std::ranges::replace(value, '_', ' ');
    std::ranges::replace(value, '-', ' ');
    return value;
}

std::string hardwareEncoderName(const std::string &codec)
{
    const std::string normalized = normalizedCodecName(codec);
    if (normalized == "h264 nvenc") {
        return "h264_nvenc";
    }
    if (normalized == "h265 nvenc" || normalized == "hevc nvenc") {
        return "hevc_nvenc";
    }
    if (normalized == "apv vulkan") {
#ifdef CSLICE_ENABLE_VULKAN_ENCODERS
        return "apv_vulkan";
#else
        std::cerr << "Vulkan encoders are disabled in this build; rebuild with CSLICE_ENABLE_VULKAN_ENCODERS=ON to use 'APV Vulkan'.\n";
        return {};
#endif
    }
    if (normalized == "apv") {
        // The software APV encoder is named differently across FFmpeg builds.
        for (const char *candidate : { "liboapv", "libopenapv", "apv" }) {
            if (avcodec_find_encoder_by_name(candidate)) {
                return candidate;
            }
        }
        return "liboapv";
    }
    return {};
}

bool isNvencEncoderName(const std::string &encoderName)
{
    return encoderName == "h264_nvenc" || encoderName == "hevc_nvenc";
}

bool isNvencCodec(const EncodingSettings &settings)
{
    return isNvencEncoderName(hardwareEncoderName(settings.codec));
}

bool hasValue(const std::vector<std::string> &arguments, size_t index)
{
    return index + 1 < arguments.size();
}

const EncodingSettings &encodingForOutput(const std::string &identifier)
{
    const auto it = job.outputEncodings.find(identifier);
    return it != job.outputEncodings.end() ? it->second : job.encoding;
}

WindowEncoding resolveWindowEncoding(const EncodingSettings &settings)
{
    WindowEncoding result;
    result.settings = settings;
    result.codec = CSlice::codecIdFromName(settings.codec);
    result.movie = CSlice::isMovieCodec(result.codec);
    return result;
}

bool anyActiveNvencOutput()
{
    for (std::size_t i = 0; i < windowOutputs.size() && i < windowEncodings.size(); ++i) {
        if (windowOutputs[i].active() && windowEncodings[i].movie && isNvencCodec(windowEncodings[i].settings)) {
            return true;
        }
    }
    return false;
}

bool isUnsignedInteger(std::string_view value)
{
    return !value.empty() && std::all_of(value.begin(), value.end(), [](unsigned char character) {
        return std::isdigit(character) != 0;
    });
}

int toInt(const std::string &value, int fallback);

bool outputIdentifierMatchesWindow(std::string_view identifier,
                                   const sgct::config::Window &window,
                                   int originalIndex)
{
    if (identifier.empty()) {
        return false;
    }

    if (isUnsignedInteger(identifier)) {
        const int index = toInt(std::string(identifier), -1);
        return index == originalIndex || index == window.id;
    }

    return window.name && *window.name == identifier;
}

bool outputRequestedForWindow(const sgct::config::Window &window, int originalIndex)
{
    return std::any_of(job.outputs.begin(), job.outputs.end(), [&window, originalIndex](const auto &outputSpec) {
        return outputIdentifierMatchesWindow(outputSpec.first, window, originalIndex);
    });
}

int toInt(const std::string &value, int fallback)
{
    try {
        return std::stoi(value);
    }
    catch (...) {
        return fallback;
    }
}

double toDouble(const std::string &value, double fallback)
{
    try {
        return std::stod(value);
    }
    catch (...) {
        return fallback;
    }
}

MappingMode mappingModeFromString(std::string mode)
{
    std::ranges::transform(mode, mode.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    std::ranges::replace(mode, '_', ' ');
    std::ranges::replace(mode, '-', ' ');

    if (mode == "sphere eac" || mode == "eac") {
        return MappingMode::SphereEac;
    }
    if (mode == "sphere eqr" || mode == "sphere" || mode == "spherical" || mode == "eqr") {
        return MappingMode::SphereEqr;
    }
    if (mode == "plane") {
        return MappingMode::Plane;
    }
    if (mode == "flat" || mode == "flat (match input)") {
        return MappingMode::Flat;
    }
    return MappingMode::Dome;
}

CSlice::StereoMode stereoModeFromString(std::string mode)
{
    std::ranges::transform(mode, mode.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    std::ranges::replace(mode, '_', ' ');
    std::ranges::replace(mode, '-', ' ');

    if (mode == "3d (side by side)" || mode == "side by side" || mode == "sbs") {
        return CSlice::StereoMode::SideBySide;
    }
    if (mode == "3d (top bottom)" || mode == "top bottom" || mode == "tb") {
        return CSlice::StereoMode::TopBottom;
    }
    if (mode == "3d (top bottom+flip)" || mode == "top bottom+flip" || mode == "tb flip") {
        return CSlice::StereoMode::TopBottomFlip;
    }
    return CSlice::StereoMode::None;
}

CSlice::GridMode gridModeFromMappingMode(MappingMode mode)
{
    switch (mode) {
        case MappingMode::SphereEqr: return CSlice::GridMode::SphereEqr;
        case MappingMode::SphereEac: return CSlice::GridMode::SphereEac;
        case MappingMode::Plane: return CSlice::GridMode::Plane;
        case MappingMode::Flat: return CSlice::GridMode::None;
        case MappingMode::Dome:
        default: return CSlice::GridMode::Dome;
    }
}

int expectedFrameCount(const SliceJob &j)
{
    if (j.inputType == SliceInputType::Video) {
        const CSlice::SliceVideoLoader::Metadata metadata = CSlice::SliceVideoLoader::probeMetadata(j.left);
        if (metadata.ok) {
            const int stop = j.stop > 0 ? std::min(j.stop, metadata.frameCount - 1) : metadata.frameCount - 1;
            return std::max(1, ImageSequenceUtils::expectedFrameCount(j.start, stop, j.steps));
        }
    }
    return std::max(1, ImageSequenceUtils::expectedFrameCount(j.start, j.stop, j.steps));
}

void normalizeVideoFrameRange(SliceJob &j)
{
    if (j.inputType != SliceInputType::Video) {
        return;
    }
    const CSlice::SliceVideoLoader::Metadata metadata = CSlice::SliceVideoLoader::probeMetadata(j.left);
    if (!metadata.ok) {
        return;
    }
    int lastFrame = std::max(0, metadata.frameCount - 1);

    // If a right-eye video is present, constrain the range to the shorter video
    if (!j.right.empty()) {
        const CSlice::SliceVideoLoader::Metadata rightMetadata = CSlice::SliceVideoLoader::probeMetadata(j.right);
        if (rightMetadata.ok && rightMetadata.frameCount > 0) {
            lastFrame = std::min(lastFrame, std::max(0, rightMetadata.frameCount - 1));
        }
    }

    j.start = std::clamp(j.start, 0, lastFrame);
    if (j.stop <= 0) {
        j.stop = lastFrame;
    }
    else {
        j.stop = std::clamp(j.stop, 0, lastFrame);
    }
}

int frameIndexForRenderedFrame(const SliceJob &j, int renderedFrame)
{
    if (j.start == j.stop) {
        return j.start;
    }

    const int step = std::max(1, j.steps);
    const int direction = j.stop >= j.start ? 1 : -1;
    const int nextFrame = j.start + (renderedFrame * step * direction);
    return direction > 0 ? std::min(nextFrame, j.stop) : std::max(nextFrame, j.stop);
}

int loadedFrameCount()
{
    return sliceLoader ? std::min(sliceLoader->loadedFrameCount(), totalFrames) : renderedFrames;
}

void reportProgress(bool force = false)
{
    diagnostics::rendered = renderedFrames;
    diagnostics::captured = capturedFrames;
    diagnostics::current = currentFrameIndex;
    const int loadedFrames = loadedFrameCount();
    const int percent = totalFrames > 0
        ? std::clamp(static_cast<int>((100.0 * static_cast<double>(renderedFrames)) / static_cast<double>(totalFrames)), 0, 100)
        : 100;
    const double elapsed = sgct::time() - startTime;
    const bool changed = loadedFrames != lastReportedLoadedFrames || renderedFrames != lastReportedRenderedFrames;
    if (!force && !changed && lastProgressReportTime >= 0.0 && elapsed - lastProgressReportTime < 0.5) {
        return;
    }

    std::cout << std::format("Progress {} {} {} {} {} {:.1f}s\n",
        percent,
        currentFrameIndex,
        loadedFrames,
        renderedFrames,
        totalFrames,
        elapsed) << std::flush;
    lastReportedLoadedFrames = loadedFrames;
    lastReportedRenderedFrames = renderedFrames;
    lastProgressReportTime = elapsed;
}

// Parses one encoding argument at arguments[i] into settings. Returns false (without
// advancing i) when the argument is not an encoding argument.
bool parseEncodingArgument(const std::vector<std::string> &arguments, size_t &i, EncodingSettings &settings)
{
    const std::string &arg = arguments[i];
    if (arg == "-codec" && hasValue(arguments, i)) {
        settings.codec = arguments[++i];
    }
    else if (arg == "-pixrate" && hasValue(arguments, i)) {
        // No longer used; accepted so command lines from older versions still parse.
        ++i;
    }
    else if (arg == "-constantquality" && hasValue(arguments, i)) {
        settings.constantQuality = std::clamp(toInt(arguments[++i], settings.constantQuality), 0, 255);
    }
    else if (arg == "-preset" && hasValue(arguments, i)) {
        settings.preset = arguments[++i];
    }
    else if (arg == "-libx-tune" && hasValue(arguments, i)) {
        settings.libxTune = arguments[++i];
    }
    else if (arg == "-nvenc-tune" && hasValue(arguments, i)) {
        settings.nvencTune = arguments[++i];
    }
    else if (arg == "-nvenc-hardware-frames") {
        settings.nvencHardwareFrames = true;
    }
    else if (arg == "-use-only-iframes") {
        settings.useOnlyIframes = true;
    }
    else if (arg == "-gop-size" && hasValue(arguments, i)) {
        settings.gopSize = std::clamp(toInt(arguments[++i], settings.gopSize), 1, 60);
    }
    else if (arg == "-encoding-bit-depth" && hasValue(arguments, i)) {
        const int bitDepth = toInt(arguments[++i], settings.encodingBitDepth);
        settings.encodingBitDepth = bitDepth >= 12 ? 12 : (bitDepth >= 10 ? 10 : 8);
    }
    else if (arg == "-codec-profile" && hasValue(arguments, i)) {
        settings.codecProfile = arguments[++i];
    }
    else if (arg == "-tile-width" && hasValue(arguments, i)) {
        settings.tileWidth = arguments[++i];
    }
    else if (arg == "-max-bitrate-mbps" && hasValue(arguments, i)) {
        settings.maxBitrateMBps = std::max(0, toInt(arguments[++i], settings.maxBitrateMBps));
    }
    else if (arg == "-parameterFile" && hasValue(arguments, i)) {
        settings.parameterFile = arguments[++i];
    }
    else {
        return false;
    }
    return true;
}

SliceJob parseSliceArguments(const std::vector<std::string> &arguments)
{
    SliceJob parsed;
    // While set, encoding arguments apply to this output's override instead of the global
    // encoding. The scope ends at the first argument that is not an encoding argument.
    std::optional<std::string> encodingScope;

    for (size_t i = 0; i < arguments.size(); ++i) {
        const std::string &arg = arguments[i];
        if (arg == "-out-encoding" && hasValue(arguments, i)) {
            encodingScope = arguments[++i];
            // A per-output encoding starts from defaults, not from the global encoding,
            // so it is fully described by the arguments that follow.
            parsed.outputEncodings[*encodingScope] = EncodingSettings{};
            continue;
        }
        if (encodingScope && parseEncodingArgument(arguments, i, parsed.outputEncodings[*encodingScope])) {
            continue;
        }
        encodingScope.reset();
        if (parseEncodingArgument(arguments, i, parsed.encoding)) {
            continue;
        }

        if (arg == "--config" && hasValue(arguments, i)) {
            parsed.config = arguments[++i];
        }
        else if (arg == "-input-type" && hasValue(arguments, i)) {
            parsed.inputType = inputTypeFromString(arguments[++i]);
        }
        else if (arg == "-left" && hasValue(arguments, i)) {
            parsed.left = arguments[++i];
        }
        else if (arg == "-right" && hasValue(arguments, i)) {
            parsed.right = arguments[++i];
        }
        else if (arg == "-start" && hasValue(arguments, i)) {
            parsed.start = toInt(arguments[++i], parsed.start);
        }
        else if (arg == "-stop" && hasValue(arguments, i)) {
            parsed.stop = toInt(arguments[++i], parsed.stop);
        }
        else if (arg == "-steps" && hasValue(arguments, i)) {
            parsed.steps = std::max(1, toInt(arguments[++i], parsed.steps));
        }
        else if (arg == "-max-encoder-load-threads" && hasValue(arguments, i)) {
            const int threadCount = toInt(arguments[++i], parsed.maxEncoderThreads);
            parsed.maxEncoderThreads = threadCount <= 0 ? 16 : std::clamp(threadCount, 1, 128);
        }
        else if (arg == "-image-delay-ms" && hasValue(arguments, i)) {
            parsed.imageDelayMs = std::max(0, toInt(arguments[++i], parsed.imageDelayMs));
        }
        else if (arg == "-image-buffering-threads" && hasValue(arguments, i)) {
            parsed.imageBufferingThreadCount = std::clamp(toInt(arguments[++i], parsed.imageBufferingThreadCount), 1, 64);
        }
        else if (arg == "-capture-gpu-slots" && hasValue(arguments, i)) {
            parsed.captureGpuSlots = std::clamp(toInt(arguments[++i], parsed.captureGpuSlots), 1, 128);
        }
        else if (arg == "-no-encode") {
            parsed.noEncode = true;
        }
        else if (arg == "-no-readback") {
            parsed.noReadback = true;
        }
        else if (arg == "-framerate" && i + 2 < arguments.size()) {
            parsed.frameRateNum = std::max(1, toInt(arguments[++i], parsed.frameRateNum));
            parsed.frameRateDen = std::max(1, toInt(arguments[++i], parsed.frameRateDen));
        }
        else if (arg == "-input-framerate-num" && hasValue(arguments, i)) {
            parsed.inputFrameRateNum = std::max(1, toInt(arguments[++i], parsed.inputFrameRateNum));
        }
        else if (arg == "-input-framerate-den" && hasValue(arguments, i)) {
            parsed.inputFrameRateDen = std::max(1, toInt(arguments[++i], parsed.inputFrameRateDen));
        }
        else if (arg == "-mapping" && hasValue(arguments, i)) {
            parsed.mappingMode = mappingModeFromString(arguments[++i]);
        }
        else if (arg == "-surface-radius" && hasValue(arguments, i)) {
            parsed.surfaceRadius = std::max(1.0, toDouble(arguments[++i], parsed.surfaceRadius));
        }
        else if (arg == "-surface-fov" && hasValue(arguments, i)) {
            parsed.surfaceFov = std::clamp(toDouble(arguments[++i], parsed.surfaceFov), 1.0, 360.0);
        }
        else if (arg == "-layer-stereo" && hasValue(arguments, i)) {
            parsed.layerStereoMode = stereoModeFromString(arguments[++i]);
        }
        else if (arg == "-layer-alpha" && hasValue(arguments, i)) {
            parsed.layerAlpha = std::clamp(toInt(arguments[++i], parsed.layerAlpha), 0, 100);
        }
        else if (arg == "-layer-roi" && i + 5 < arguments.size()) {
            parsed.layerRoiEnabled = toInt(arguments[++i], parsed.layerRoiEnabled ? 1 : 0) != 0;
            const float roiX = static_cast<float>(std::clamp(toDouble(arguments[++i], parsed.layerRoi.x), 0.0, 1.0));
            const float roiY = static_cast<float>(std::clamp(toDouble(arguments[++i], parsed.layerRoi.y), 0.0, 1.0));
            const float roiW = static_cast<float>(std::clamp(toDouble(arguments[++i], parsed.layerRoi.z), 0.001, 1.0));
            const float roiH = static_cast<float>(std::clamp(toDouble(arguments[++i], parsed.layerRoi.w), 0.001, 1.0));
            parsed.layerRoi = glm::vec4(std::min(roiX, 1.0f - roiW), std::min(roiY, 1.0f - roiH), roiW, roiH);
        }
        else if (arg == "-layer-rotate" && i + 3 < arguments.size()) {
            parsed.layerRotate.x = static_cast<float>(std::clamp(toDouble(arguments[++i], parsed.layerRotate.x), -360.0, 360.0));
            parsed.layerRotate.y = static_cast<float>(std::clamp(toDouble(arguments[++i], parsed.layerRotate.y), -360.0, 360.0));
            parsed.layerRotate.z = static_cast<float>(std::clamp(toDouble(arguments[++i], parsed.layerRotate.z), -360.0, 360.0));
        }
        else if (arg == "-plane-orientation" && i + 3 < arguments.size()) {
            parsed.planeAzimuth = std::clamp(toDouble(arguments[++i], parsed.planeAzimuth), -360.0, 360.0);
            parsed.planeElevation = std::clamp(toDouble(arguments[++i], parsed.planeElevation), -180.0, 180.0);
            parsed.planeRoll = std::clamp(toDouble(arguments[++i], parsed.planeRoll), -360.0, 360.0);
        }
        else if (arg == "-plane-position" && i + 3 < arguments.size()) {
            parsed.planeDistance = std::max(1.0, toDouble(arguments[++i], parsed.planeDistance));
            parsed.planeHorizontal = toDouble(arguments[++i], parsed.planeHorizontal);
            parsed.planeVertical = toDouble(arguments[++i], parsed.planeVertical);
        }
        else if (arg == "-plane-size" && i + 3 < arguments.size()) {
            parsed.planeWidth = std::max(0.0, toDouble(arguments[++i], parsed.planeWidth));
            parsed.planeHeight = std::max(0.0, toDouble(arguments[++i], parsed.planeHeight));
            parsed.planeAspectRatio = static_cast<std::uint8_t>(std::clamp(toInt(arguments[++i], parsed.planeAspectRatio), 0, 2));
        }
        else if (arg == "-flat-width" && hasValue(arguments, i)) {
            parsed.flatWidth = std::max(0, toInt(arguments[++i], parsed.flatWidth));
        }
        else if (arg == "-image-error-behavior" && hasValue(arguments, i)) {
            parsed.imageErrorBehavior = imageErrorBehaviorFromString(arguments[++i]);
        }
        else if (arg == "--video-decoding-mode" && hasValue(arguments, i)) {
            parsed.videoDecodingMode = videoDecodingModeFromString(arguments[++i]);
        }
        else if (arg == "-image-size-warning-percent" && hasValue(arguments, i)) {
            parsed.imageSizeWarningPercent = std::clamp(toInt(arguments[++i], parsed.imageSizeWarningPercent), 0, 100);
        }
        else if (arg == "-verify-only") {
            parsed.verifyOnly = true;
            parsed.noEncode = true;
            parsed.noReadback = true;
        }
        else if (arg == "-out" && i + 2 < arguments.size()) {
            const std::string identifier = arguments[++i];
            const std::string output = arguments[++i];
            parsed.outputs.emplace_back(identifier, output);
        }
        else if (arg == "-out-metadata" && i + 3 < arguments.size()) {
            const std::string identifier = arguments[++i];
            const std::string key = arguments[++i];
            const std::string value = arguments[++i];
            parsed.outputMetadata[identifier].emplace_back(key, value);
        }
        else if (arg == "-upsidedown") {
            parsed.upsideDown = true;
        }
        else if (arg == "-warping") {
            parsed.warping = true;
        }
        else if (arg == "-blend-mask") {
            parsed.blendMask = true;
        }
        else if (arg == "-straight-alpha") {
            parsed.straightAlpha = true;
        }
    }

    return parsed;
}

std::vector<std::string> sgctArguments(const SliceJob &parsed)
{
    std::vector<std::string> arguments;
    if (parsed.config) {
        arguments.emplace_back("--config");
        arguments.emplace_back(*parsed.config);
    }
    return arguments;
}

std::string mappingModeString(MappingMode mode)
{
    switch (mode) {
        case MappingMode::SphereEqr: return "Sphere EQR";
        case MappingMode::SphereEac: return "Sphere EAC";
        case MappingMode::Plane: return "Plane";
        case MappingMode::Flat: return "Flat";
        case MappingMode::Dome:
        default: return "Dome";
    }
}

constexpr std::string_view FlatOutputName = "Flat";

// Size of one eye of the left input after stereo layout and ROI, i.e. the content drawn by the screen quad.
bool flatOutputResolution(const SliceJob &j, int &width, int &height, std::string &error)
{
    int inputWidth = 0;
    int inputHeight = 0;
    if (j.inputType == SliceInputType::Video) {
        const CSlice::SliceVideoLoader::Metadata metadata = CSlice::SliceVideoLoader::probeMetadata(j.left);
        if (!metadata.ok) {
            error = metadata.error.empty() ? "Could not probe input video" : metadata.error;
            return false;
        }
        inputWidth = metadata.width;
        inputHeight = metadata.height;
    }
    else {
        CSlice::Wuffs::ImageInfo info;
        if (!CSlice::Wuffs::readImageInfo(j.left, info, &error)) {
            if (error.empty()) {
                error = "Could not read input image header";
            }
            return false;
        }
        inputWidth = info.width;
        inputHeight = info.height;
    }
    if (inputWidth <= 0 || inputHeight <= 0) {
        error = "Input has no valid dimensions";
        return false;
    }

    double eyeWidth = inputWidth;
    double eyeHeight = inputHeight;
    if (j.layerRoiEnabled) {
        eyeWidth *= j.layerRoi.z;
        eyeHeight *= j.layerRoi.w;
    }
    switch (j.layerStereoMode) {
        case CSlice::StereoMode::SideBySide:
            eyeWidth *= 0.5;
            break;
        case CSlice::StereoMode::TopBottom:
            eyeHeight *= 0.5;
            break;
        case CSlice::StereoMode::TopBottomFlip:
            // The shader rotates the eye a quarter turn.
            std::swap(eyeWidth, eyeHeight);
            eyeWidth *= 0.5;
            break;
        default:
            break;
    }

    // Only downscaling is allowed.
    if (j.flatWidth > 0 && j.flatWidth < eyeWidth) {
        eyeHeight *= j.flatWidth / eyeWidth;
        eyeWidth = j.flatWidth;
    }

    // Even dimensions keep 4:2:0 encoders happy.
    width = std::max(2, static_cast<int>(std::lround(eyeWidth)) & ~1);
    height = std::max(2, static_cast<int>(std::lround(eyeHeight)) & ~1);
    return true;
}

// A single window whose framebuffer matches the input, so the screen quad covers the full content.
sgct::config::Cluster buildFlatCluster(int width, int height)
{
    constexpr int MaxPreviewWidth = 1280;
    constexpr int MaxPreviewHeight = 720;
    const double previewScale = std::min({ 1.0,
        static_cast<double>(MaxPreviewWidth) / width,
        static_cast<double>(MaxPreviewHeight) / height });

    const float aspect = static_cast<float>(width) / static_cast<float>(height);
    sgct::config::ProjectionPlane plane;
    plane.lowerLeft = glm::vec3(-aspect, -1.f, -2.f);
    plane.upperLeft = glm::vec3(-aspect, 1.f, -2.f);
    plane.upperRight = glm::vec3(aspect, 1.f, -2.f);

    sgct::config::Viewport viewport;
    viewport.position = glm::vec2(0.f, 0.f);
    viewport.size = glm::vec2(1.f, 1.f);
    viewport.projection = plane;

    sgct::config::Window window;
    window.id = 0;
    window.name = std::string(FlatOutputName);
    window.isFullScreen = false;
    window.pos = glm::ivec2(0, 0);
    window.size = glm::ivec2(
        std::max(1, static_cast<int>(width * previewScale)),
        std::max(1, static_cast<int>(height * previewScale)));
    window.resolution = glm::ivec2(width, height);
    window.viewports.push_back(std::move(viewport));

    sgct::config::Node node;
    node.address = "127.0.0.1";
    node.port = 20401;
    node.windows.push_back(std::move(window));

    sgct::config::Cluster cluster;
    cluster.success = true;
    cluster.serverAddress = "127.0.0.1";
    cluster.users.emplace_back();
    cluster.nodes.push_back(std::move(node));
    return cluster;
}

bool clusterHasUser(const sgct::config::Cluster &cluster, std::string_view name)
{
    return std::any_of(cluster.users.begin(), cluster.users.end(), [name](const sgct::config::User &user) {
        return user.name.value_or(std::string("default")) == name;
    });
}

void ensureSafeViewportUsers(sgct::config::Cluster &cluster)
{
    if (cluster.users.empty()) {
        sgct::config::User defaultUser;
        defaultUser.name = "default";
        cluster.users.push_back(std::move(defaultUser));
    }

    for (sgct::config::Node &node : cluster.nodes) {
        for (sgct::config::Window &window : node.windows) {
            for (sgct::config::Viewport &viewport : window.viewports) {
                if (!viewport.user) {
                    continue;
                }

                if (viewport.user->empty() || !clusterHasUser(cluster, *viewport.user)) {
                    std::cerr << std::format(
                        "Viewport references unknown SGCT user '{}'; using default user instead.\n",
                        *viewport.user);
                    viewport.user.reset();
                }
            }
        }
    }
}

void applyNodeModeClusterDefaults(sgct::config::Cluster &cluster)
{
    for (sgct::config::Node &node : cluster.nodes) {
        node.vsync = false;
        for (sgct::config::Window &window : node.windows) {
            window.alpha = false;
            window.takeScreenshot = false;
        }
    }
}

void keepOnlyRequestedOutputWindows(sgct::config::Cluster &cluster)
{
    if (job.outputs.empty()) {
        return;
    }

    int originalIndex = 0;
    int removedCount = 0;
    for (sgct::config::Node &node : cluster.nodes) {
        std::vector<sgct::config::Window> requestedWindows;
        requestedWindows.reserve(node.windows.size());
        for (sgct::config::Window &window : node.windows) {
            if (outputRequestedForWindow(window, originalIndex)) {
                requestedWindows.push_back(std::move(window));
            }
            else {
                ++removedCount;
            }
            ++originalIndex;
        }
        node.windows = std::move(requestedWindows);
    }

    if (removedCount > 0) {
        std::cout << std::format("Removed {} unselected SGCT output window(s) from the render configuration\n", removedCount) << std::flush;
    }
}

bool isTextureMappedProjection(const sgct::config::Viewport &viewport)
{
    return std::holds_alternative<sgct::config::TextureMappedProjection>(viewport.projection);
}

void configureCsliceWarping(sgct::config::Cluster &cluster)
{
    warpWindowConfigs.clear();

    for (sgct::config::Node &node : cluster.nodes) {
        for (sgct::config::Window &window : node.windows) {
            CSlice::SliceRenderer::WarpWindowConfig windowConfig;
            windowConfig.id = window.id;
            windowConfig.name = window.name.value_or(std::string());
            windowConfig.viewports.reserve(window.viewports.size());

            for (sgct::config::Viewport &viewport : window.viewports) {
                CSlice::SliceRenderer::WarpViewportConfig viewportConfig;
                if (job.warping) {
                    viewportConfig.correctionMesh = viewport.correctionMeshTexture.value_or(std::filesystem::path());
                    if (job.blendMask) {
                        viewportConfig.blendMask = viewport.blendMaskTexture.value_or(std::filesystem::path());
                        viewportConfig.blackLevelMask = viewport.blackLevelMaskTexture.value_or(std::filesystem::path());
                    }
                    viewportConfig.textureRenderMode = isTextureMappedProjection(viewport);
                    windowConfig.viewports.push_back(std::move(viewportConfig));
                }

                viewport.correctionMeshTexture.reset();
                viewport.blendMaskTexture.reset();
                viewport.blackLevelMaskTexture.reset();
            }

            if (job.warping) {
                warpWindowConfigs.push_back(std::move(windowConfig));
            }
        }
    }
}

void preWindow()
{
    for (const std::unique_ptr<sgct::Window> &window : sgct::Engine::instance().windows()) {
        window->setRenderWhileHidden(true);
        window->setFixResolution(true);
        window->setTakeScreenshot(false);
    }
}

void initOpenGL(GLFWwindow *)
{
    SliceRenderer = std::make_unique<CSlice::SliceRenderer>();
    SliceRenderer->configureWarping(warpWindowConfigs);
    SliceRenderer->setStraightAlphaOutput(job.straightAlpha);
    SliceRenderer->initializeGL(job.surfaceRadius, job.surfaceFov);
    totalFrames = expectedFrameCount(job);
}

std::vector<std::byte> encode()
{
    std::vector<std::byte> data;
    sgct::serializeObject(data, currentFrameIndex);
    sgct::serializeObject(data, totalFrames);
    sgct::serializeObject(data, receivedTerminate);
    return data;
}

void decode(const std::vector<std::byte> &data)
{
    unsigned int pos = 0;
    sgct::deserializeObject(data, pos, currentFrameIndex);
    sgct::deserializeObject(data, pos, totalFrames);
    sgct::deserializeObject(data, pos, receivedTerminate);
}

void preSync()
{
    if (sgct::Engine::instance().isServer() && receivedTerminate) {
        sgct::Engine::instance().terminate();
    }
}

bool pumpMovieOutputs(bool block = false);
bool prepareNextFrame();

void postSyncPreDraw()
{
    if (sliceLoader && loaderPauseApplied != pauseRequested.load()) {
        loaderPauseApplied = pauseRequested.load();
        sliceLoader->setPaused(loaderPauseApplied);
        if (!loaderPauseApplied) {
            // The loader may reuse all textures afterwards.
            pumpMovieOutputs(true);
            currentFrameIndex = frameIndexForRenderedFrame(job, capturedFrames);
            sliceLoader->resetLoadingFromFrame(currentFrameIndex);
        }
    }

    if (receivedTerminate) {
        sgct::Engine::instance().terminate();
        return;
    }

    if (pauseRequested) {
        diagnostics::setPhase(diagnostics::Phase::Paused);
        shouldCapture = false;
        reportProgress(false);
        return;
    }

    if (!sliceLoader || sliceLoader->empty()) {
        sgct::Engine::instance().terminate();
        return;
    }

    // SGCT draws and swaps all windows after every call. Doing that while there is nothing new to
    // draw takes time from the work that is waited for, so sleep here until the next frame is
    // ready. Return now and then so that SGCT can handle window events.
    constexpr auto maxWait = std::chrono::milliseconds(100);
    // The loader and the encoders wake this thread, but the GPU does not.
    constexpr auto pollInterval = std::chrono::milliseconds(2);
    const auto returnAt = std::chrono::steady_clock::now() + maxWait;
    while (!prepareNextFrame() && loaderSignalsWork && !pauseRequested && !receivedTerminate &&
           std::chrono::steady_clock::now() < returnAt) {
        workSignal.wait(pollInterval);
    }
}

// Sets shouldCapture when the next frame can be drawn and captured. Returns false when that has
// to wait for the loader, the GPU or an encoder.
bool prepareNextFrame()
{
    shouldCapture = false;
    if (movieOutput && !pumpMovieOutputs()) {
        return true; // postDraw() handles the error
    }

    if (capturedFrames >= totalFrames && renderedFrames >= totalFrames) {
        std::cout << "All done\n" << std::flush;
        sgct::Engine::instance().terminate();
        return true;
    }

    if (capturedFrames >= totalFrames) {
        reportProgress(false);
        return false;
    }

    currentFrameIndex = frameIndexForRenderedFrame(job, capturedFrames);
    sliceLoader->uploadPendingTextures(currentFrameIndex, true);

    const bool continueOnImageError = job.imageErrorBehavior == ImageErrorBehavior::Continue;
    const bool frameReady = sliceLoader->showFrame(currentFrameIndex, continueOnImageError);
    const int loadedFrameIndex = sliceLoader->currentFrameIndex();
    if (const std::optional<CSlice::SliceVerificationError> failure = sliceLoader->takeFirstFailure()) {
        reportCriticalError(std::format("Failed to read input {}: {}",
            job.inputType == SliceInputType::Video ? "video" : "image",
            failure->message), failure->path);
        if (job.imageErrorBehavior == ImageErrorBehavior::Pause) {
            pauseRequested = true;
            std::cout << "Paused\n" << std::flush;
        }
        else if (job.imageErrorBehavior != ImageErrorBehavior::Continue) {
            receivedTerminate = true;
            sgct::Engine::instance().terminate();
        }
    }

    if (!frameReady || (loadedFrameIndex > 0 && loadedFrameIndex != currentFrameIndex)) {
        diagnostics::setPhase(diagnostics::Phase::WaitingForFrame);
        reportProgress(false);
        return false;
    }

    if (movieOutput && !job.noReadback && movieReadbackQueueFull()) {
        diagnostics::setPhase(diagnostics::Phase::WaitingForReadbackSlot);
        reportProgress(false);
        return false;
    }

    diagnostics::setPhase(diagnostics::Phase::Capturing);
    shouldCapture = true;
    return true;
}

void draw(const sgct::RenderData &data)
{
    if (!sliceLoader || !SliceRenderer) {
        return;
    }

    const bool rightEye = data.frustumMode == sgct::FrustumMode::StereoRight;
    const CSlice::SliceLayer* layer = sliceLoader->layerForEye(rightEye);
    if (!layer || layer->textureId == 0) {
        return;
    }

    const std::string &windowName = data.window.name();
    const int gridModeOverride = windowName.rfind("DomeMaster", 0) == 0
        ? static_cast<int>(CSlice::GridMode::None)
        : -1;

    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_BLEND);

    if (job.warping) {
        SliceRenderer->renderLayerWithWarp(data, *layer, data.frustumMode, 0.0f, gridModeOverride);
    }
    else {
        SliceRenderer->renderLayer(data, *layer, data.frustumMode, 0.0f, gridModeOverride);
    }

    glDepthMask(GL_TRUE);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
}

bool captureTexture(sgct::Window &window, CSlice::SliceCaptureOutput &output)
{
    const GLuint texture = window.frameBufferTextureEye(sgct::Eye::MonoOrLeft);
    if (texture == 0) {
        return false;
    }

    const glm::ivec2 resolution = window.framebufferResolution();
    if (resolution.x <= 0 || resolution.y <= 0) {
        return false;
    }

    output.setResolution(resolution);
    const size_t bytes = static_cast<size_t>(resolution.x) * static_cast<size_t>(resolution.y) * static_cast<size_t>(output.bytesPerPixel());
    if (output.pixels().size() != bytes) {
        output.pixels().resize(bytes);
    }

    window.makeOpenGLContextCurrent();
    glBindTexture(GL_TEXTURE_2D, texture);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glGetTexImage(GL_TEXTURE_2D, 0, output.pixelFormat(), GL_UNSIGNED_BYTE, output.pixels().data());
    glBindTexture(GL_TEXTURE_2D, 0);
    return true;
}

bool verifySource(const CSlice::SliceSourceOptions &options)
{
    CSlice::SliceImageLoader::VerificationResult result = CSlice::SliceImageLoader::verifySource(options,
        job.imageBufferingThreadCount,
        reportVerificationProgress,
        const_cast<std::string *>(&options.identifier),
        job.imageSizeWarningPercent);
    for (const CSlice::SliceImageLoader::VerificationError &warning : result.warnings) {
        std::cout << std::format("VerificationWarning {} input: {} ({})\n",
            options.identifier,
            warning.message,
            CSlice::pathToUtf8(warning.path)) << std::flush;
    }
    if (!result.ok) {
        for (const CSlice::SliceImageLoader::VerificationError &error : result.errors) {
            reportCriticalError(std::format("Failed to verify {} input: {}", options.identifier, error.message), error.path);
        }
        return false;
    }
    return true;
}

bool verifySliceInputs()
{
    if (job.inputType == SliceInputType::Video) {
        std::cout << "Video input verification is skipped.\n" << std::flush;
        return true;
    }
    verificationStartTime = std::chrono::steady_clock::now();
    bool ok = verifySource(sourceOptions(job.left, "left"));
    if (!job.right.empty()) {
        ok = verifySource(sourceOptions(job.right, "right")) && ok;
    }

    std::cout << "Verification complete\n" << std::flush;
    return ok;
}

// Hands the frames that have arrived from the GPU to the encoders. With block it waits for all
// that were started. Returns false when an encoder failed.
bool pumpMovieOutputs(bool block)
{
    bool ok = true;
    int readBackFrames = capturedFrames;
    for (std::size_t i = 0; i < windowOutputs.size(); ++i) {
        CSlice::SliceCaptureOutput &output = windowOutputs[i];
        if (!output.active() || !windowEncodings[i].movie) {
            continue;
        }
        ok = output.pump(block) && ok;
        readBackFrames = std::min(readBackFrames, output.readBackFrameCount());
    }

    // The GPU has drawn these frames, so their textures can take new images.
    if (sliceLoader && readBackFrames > releasedFrames) {
        releasedFrames = readBackFrames;
        sliceLoader->releaseFrame(frameIndexForRenderedFrame(job, releasedFrames - 1));
    }
    if (ok && movieOutput && !job.noEncode && !job.noReadback) {
        renderedFrames = std::min(encodedMovieFrameCount(), totalFrames);
    }
    return ok;
}

bool movieReadbackQueueFull()
{
    for (const CSlice::SliceCaptureOutput &output : windowOutputs) {
        if (output.active() && output.readbackQueueFull()) {
            return true;
        }
    }
    return false;
}

int encodedMovieFrameCount()
{
    int result = totalFrames;
    bool hasActiveOutput = false;
    for (const CSlice::SliceCaptureOutput &output : windowOutputs) {
        if (!output.active() || !output.hasEncoder()) {
            continue;
        }
        hasActiveOutput = true;
        result = std::min(result, output.encodedFrameCount());
    }
    return hasActiveOutput ? result : renderedFrames;
}

void postDraw()
{
    if (!sgct::Engine::instance().isServer()) {
        return;
    }

    if (sliceLoader) {
        sliceLoader->uploadPendingTextures(currentFrameIndex, false);
    }

    bool fatalEncodingError = movieOutput && !pumpMovieOutputs();
    if (fatalEncodingError) {
        reportProgress(true);
        receivedTerminate = true;
        std::cout << "Done\n" << std::flush;
        sgct::Engine::instance().terminate();
        return;
    }

    if (!shouldCapture) {
        reportProgress(true);
        if (capturedFrames >= totalFrames && renderedFrames >= totalFrames) {
            std::cout << "Done\n" << std::flush;
            sgct::Engine::instance().terminate();
        }
        return;
    }

    if (job.noReadback) {
        if (movieOutput && !job.noEncode && anyActiveNvencOutput()) {
            std::cerr << "Encoding without OpenGL readback requires that all outputs use NVENC and get their frames straight from the GPU's memory. Disable Run without readback, or enable Run without encoding.\n";
            fatalEncodingError = true;
        }
        if (fatalEncodingError) {
            reportProgress(true);
            receivedTerminate = true;
            std::cout << "Done\n" << std::flush;
            sgct::Engine::instance().terminate();
            return;
        }
        if (sliceLoader) {
            sliceLoader->releaseFrame(currentFrameIndex);
        }
        capturedFrames = std::min(capturedFrames + 1, totalFrames);
        renderedFrames = std::min(capturedFrames, totalFrames);
        reportProgress(true);
        shouldCapture = false;
        if (capturedFrames >= totalFrames && renderedFrames >= totalFrames) {
            std::cout << "Done\n" << std::flush;
            sgct::Engine::instance().terminate();
        }
        return;
    }

    const std::vector<std::unique_ptr<sgct::Window>> &windows = sgct::Engine::instance().windows();
    int activeOutputCount = 0;
    int capturedOutputCount = 0;
    for (size_t i = 0; !fatalEncodingError && i < windows.size() && i < windowOutputs.size(); ++i) {
        CSlice::SliceCaptureOutput &output = windowOutputs[i];
        if (!output.active()) {
            continue;
        }
        ++activeOutputCount;

        const WindowEncoding &windowEncoding = windowEncodings[i];
        if (windowEncoding.movie) {
            if (!output.startReadback(*windows[i], capturedFrames)) {
                std::cerr << std::format("Failed to queue movie readback for window {} source frame {}\n", i, currentFrameIndex);
                fatalEncodingError = true;
                continue;
            }
        }
        else {
            if (!captureTexture(*windows[i], output)) {
                std::cerr << std::format("Failed to capture output window {} for source frame {}\n", i, currentFrameIndex);
                fatalEncodingError = true;
                continue;
            }

            const std::filesystem::path frameOutput = CSlice::numberedOutputPath(output.outputPath(), currentFrameIndex);
            if (frameOutput.has_parent_path()) {
                std::filesystem::create_directories(frameOutput.parent_path());
            }
            if (!CSlice::SliceEncoder::encodeStill(frameOutput,
                    windowEncoding.codec,
                    output.resolution().x,
                    output.resolution().y,
                    output.pixels().data(),
                    windowEncoding.settings.constantQuality,
                    windowEncoding.settings.parameterFile))
            {
                std::cerr << std::format("Failed to write image output '{}'\n", CSlice::pathToUtf8(frameOutput));
                fatalEncodingError = true;
                continue;
            }
        }
        ++capturedOutputCount;
    }

    if (activeOutputCount == 0 || capturedOutputCount != activeOutputCount) {
        fatalEncodingError = true;
    }

    if (!fatalEncodingError) {
        capturedFrames = std::min(capturedFrames + 1, totalFrames);
        if (!movieOutput) {
            if (sliceLoader) {
                sliceLoader->releaseFrame(currentFrameIndex);
            }
            renderedFrames = capturedFrames;
        }
        else if (job.noEncode) {
            renderedFrames = std::min(renderedFrames + 1, totalFrames);
        }
    }
    reportProgress(true);

    shouldCapture = false;
    if (fatalEncodingError || (capturedFrames >= totalFrames && renderedFrames >= totalFrames)) {
        if (fatalEncodingError) {
            receivedTerminate = true;
        }
        std::cout << "Done\n" << std::flush;
        sgct::Engine::instance().terminate();
    }
}

void cleanup()
{
    diagnostics::setPhase(diagnostics::Phase::Finishing);
    if (movieOutput && !pumpMovieOutputs(true)) {
        receivedTerminate = true;
    }
    {
        // Encoders hold frames back until the end of the movie. Let them all finish at once.
        std::vector<std::future<bool>> movies;
        for (CSlice::SliceCaptureOutput &output : windowOutputs) {
            movies.push_back(std::async(std::launch::async, [&output]() { return output.finishMovie(); }));
        }
        for (std::future<bool> &movie : movies) {
            if (!movie.get()) {
                receivedTerminate = true;
            }
        }
    }
    sgct::Window::makeSharedContextCurrent();
    windowOutputs.clear();

    // The watchdog reads the loader, so it must stop before the loader is destroyed.
    diagnostics::stop();
    sliceLoader.reset();
    SliceRenderer.reset();

    const double elapsed = sgct::time() - startTime;
    std::cout << std::format("Exporting took {:.1f}s\n", elapsed) << std::flush;
}

void keyboard(sgct::Key key, sgct::Modifier, sgct::Action action, int, sgct::Window *)
{
    if (key == sgct::Key::Esc && action == sgct::Action::Press) {
        receivedTerminate = true;
    }
}

void externalDecode(const char *message, int size)
{
    const std::string_view payload(message, static_cast<size_t>(std::max(0, size)));
    if (payload.find("terminate") != std::string_view::npos) {
        receivedTerminate = true;
    }
}

void externalStatus(bool connected)
{
    externalConnected = connected;
    std::cout << (connected ? "External control connected\n" : "External control disconnected\n") << std::flush;
}

CSlice::SliceSourceOptions sourceOptions(const std::string &path,
                                                 std::string identifier,
                                                 bool validateSequenceFrames)
{
    CSlice::SliceSourceOptions options;
    options.input = path;
    options.identifier = std::move(identifier);
    options.start = job.start;
    options.stop = job.stop;
    options.step = job.steps;
    options.imageDelayMs = job.imageDelayMs;
    options.videoDecodingMode = videoDecodingModeString(job.videoDecodingMode);
    options.validateSequenceFrames = validateSequenceFrames;
    return options;
}

CSlice::SliceRenderOptions renderOptions()
{
    CSlice::SliceRenderOptions options;
    options.gridMode = gridModeFromMappingMode(job.mappingMode);
    options.stereoMode = job.layerStereoMode;
    options.alpha = 1.0f;
    options.alpha = static_cast<float>(job.layerAlpha) / 100.f;
    options.flipY = !job.upsideDown;
    options.rotate = job.layerRotate;
    options.roiEnabled = job.layerRoiEnabled;
    options.roi = job.layerRoi;
    options.planeAzimuth = job.planeAzimuth;
    options.planeElevation = job.planeElevation;
    options.planeRoll = job.planeRoll;
    options.planeDistance = job.planeDistance;
    options.planeHorizontal = job.planeHorizontal;
    options.planeVertical = job.planeVertical;
    options.planeWidth = job.planeWidth > 0.0 ? job.planeWidth : job.surfaceRadius * 2.0;
    options.planeHeight = job.planeHeight > 0.0 ? job.planeHeight : job.surfaceRadius;
    options.planeAspectRatio = job.planeAspectRatio;
    return options;
}

bool prepareSliceLoader()
{
    if (job.inputType == SliceInputType::Video) {
        sliceLoader = std::make_unique<CSlice::SliceVideoLoader>();
    }
    else {
        sliceLoader = std::make_unique<CSlice::SliceImageLoader>();
    }
    sliceLoader->configureBudgets(job.imageBufferingThreadCount);
    const CSlice::SliceRenderOptions layerRenderOptions = renderOptions();

    std::string error;
    if (!sliceLoader->addSource(sourceOptions(job.left, "left", false),
            layerRenderOptions,
            &error)) {
        std::cerr << std::format("Failed to prepare left/input layer: {}\n", error);
        return false;
    }

    if (!job.right.empty()) {
        error.clear();
        if (!sliceLoader->addSource(sourceOptions(job.right, "right", false),
                layerRenderOptions,
                &error)) {
            std::cerr << std::format("Failed to prepare right/input layer: {}\n", error);
            return false;
        }
    }

    loaderSignalsWork = sliceLoader->setWorkSignal(&workSignal);
    sliceLoader->initializeGL();
    sliceLoader->startLoading();
    diagnostics::start();
    std::cout << std::format("{} loader using {} worker thread-owned texture slot(s), requested {}\n",
        inputTypeString(job.inputType),
        sliceLoader->effectiveLoadingThreadCount(),
        job.imageBufferingThreadCount) << std::flush;
    return true;
}

std::optional<size_t> windowIndexForOutput(const std::string &identifier)
{
    const std::vector<std::unique_ptr<sgct::Window>> &windows = sgct::Engine::instance().windows();
    if (isUnsignedInteger(identifier)) {
        const int index = toInt(identifier, -1);
        for (size_t i = 0; i < windows.size(); ++i) {
            if (windows[i]->id() == index) {
                return i;
            }
        }
        if (index >= 0 && static_cast<size_t>(index) < windows.size()) {
            return static_cast<size_t>(index);
        }
    }
    else {
        for (size_t i = 0; i < windows.size(); ++i) {
            if (windows[i]->name() == identifier) {
                return i;
            }
        }
    }
    return std::nullopt;
}

// All H.265 movies that use the same encoder are encoded at the same time and compete for it.
// Returns the share of the pixels that each window has among them, or 0 for all other windows.
// hardwareEncoder is empty for x265.
std::vector<double> hevcPixelShares(std::string_view hardwareEncoder)
{
    const std::vector<std::unique_ptr<sgct::Window>> &windows = sgct::Engine::instance().windows();
    std::vector<double> pixels(windows.size(), 0.0);
    for (const auto &[identifier, outputPath] : job.outputs) {
        const EncodingSettings &encoding = encodingForOutput(identifier);
        const WindowEncoding windowEncoding = resolveWindowEncoding(encoding);
        const std::optional<size_t> index = windowIndexForOutput(identifier);
        if (index && windowEncoding.movie && windowEncoding.codec == AV_CODEC_ID_HEVC && hardwareEncoderName(encoding.codec) == hardwareEncoder) {
            const glm::ivec2 resolution = windows[*index]->framebufferResolution();
            pixels[*index] = static_cast<double>(resolution.x) * static_cast<double>(resolution.y);
        }
    }

    const double totalPixels = std::accumulate(pixels.begin(), pixels.end(), 0.0);
    if (totalPixels > 0.0) {
        for (double &share : pixels) {
            share /= totalPixels;
        }
    }
    return pixels;
}

void initializeEncoders()
{
    const std::vector<std::unique_ptr<sgct::Window>> &windows = sgct::Engine::instance().windows();
    const std::vector<double> x265Shares = hevcPixelShares("");
    const std::vector<double> nvencShares = hevcPixelShares("hevc_nvenc");
    windowOutputs.clear();
    windowOutputs.resize(windows.size());
    windowEncodings.clear();
    windowEncodings.resize(windows.size(), resolveWindowEncoding(job.encoding));
    CSlice::BufferRef cudaDevice; // all NVENC outputs share it

    for (const std::pair<std::string, std::string> &outputSpec : job.outputs) {
        const std::string &identifier = outputSpec.first;
        const std::string &outputPath = outputSpec.second;
        if (identifier.empty() || outputPath.empty()) {
            continue;
        }

        const std::optional<size_t> outputIndex = windowIndexForOutput(identifier);
        if (!outputIndex) {
            reportCriticalError(std::format("No SGCT window output matches identifier '{}'", identifier));
            outputMissing = true;
            continue;
        }

        const EncodingSettings &encoding = encodingForOutput(identifier);
        windowEncodings[*outputIndex] = resolveWindowEncoding(encoding);
        const WindowEncoding &windowEncoding = windowEncodings[*outputIndex];
        if (job.outputEncodings.contains(identifier)) {
            std::cout << std::format("Output '{}' uses per-output encoding: codec {}\n", identifier, encoding.codec) << std::flush;
        }

        CSlice::SliceCaptureOutput& output = windowOutputs[*outputIndex];
        output.configure(
            outputPath,
            GL_BGR,
            3,
            job.captureGpuSlots,
            &workSignal
        );
        if (output.outputPath().has_parent_path()) {
            std::filesystem::create_directories(output.outputPath().parent_path());
        }

        if (!windowEncoding.movie) {
            continue;
        }
        if (job.noEncode) {
            continue;
        }

        CSlice::SliceCaptureOutput::EncoderOptions options;
        options.codec = windowEncoding.codec;
        options.hardwareEncoderName = hardwareEncoderName(encoding.codec);
        options.frameRateNum = job.frameRateNum;
        options.frameRateDen = job.frameRateDen;
        options.inputFrameRateNum = job.inputFrameRateNum;
        options.inputFrameRateDen = job.inputFrameRateDen;
        options.constantQuality = encoding.constantQuality;
        options.preset = encoding.preset;
        options.libxTune = encoding.libxTune;
        options.nvencTune = encoding.nvencTune;
        options.nvencHardwareFrames = encoding.nvencHardwareFrames;
        if (isNvencEncoderName(options.hardwareEncoderName)) {
            if (!cudaDevice) {
                cudaDevice = CSlice::SliceCudaTransfer::createDevice();
            }
            options.cudaDevice = cudaDevice.get();
        }
        options.encodingBitDepth = encoding.encodingBitDepth;
        options.codecProfile = encoding.codecProfile;
        options.tileWidth = encoding.tileWidth;
        options.maxBitrateMBps = encoding.maxBitrateMBps;
        options.parameterFile = encoding.parameterFile;
        options.useOnlyIframes = encoding.useOnlyIframes;
        options.gopSize = encoding.gopSize;
        options.maxEncoderThreads = static_cast<unsigned int>(job.maxEncoderThreads);
        if (const double share = x265Shares[*outputIndex]; share > 0.0) {
            const double cpuThreads = std::max(1u, std::thread::hardware_concurrency());
            options.maxEncoderThreads = std::clamp(static_cast<unsigned int>(std::ceil(cpuThreads * share)), 1u, options.maxEncoderThreads);
        }
        // Several movies keep all encoders of the GPU busy, but a single one only uses one of them.
        options.nvencSplitPictures = nvencShares[*outputIndex] > 0.5;
        if (const auto metadata = job.outputMetadata.find(identifier); metadata != job.outputMetadata.end()) {
            for (const auto &[key, value] : metadata->second) {
                std::string resolved = value;
                const std::string placeholder = "{frames}";
                for (size_t at = resolved.find(placeholder); at != std::string::npos;
                     at = resolved.find(placeholder, at))
                {
                    const std::string frames = std::to_string(totalFrames);
                    resolved.replace(at, placeholder.size(), frames);
                    at += frames.size();
                }
                options.containerMetadata.emplace_back(key, std::move(resolved));
            }
        }

        if (!output.initializeMovie(*windows[*outputIndex], options)) {
            reportCriticalError(std::format("Failed to initialize encoder for window '{}' output '{}'",
                identifier, CSlice::pathToUtf8(output.outputPath())));
            output.setActive(false);
            outputMissing = true;
        }
        else if (isNvencEncoderName(options.hardwareEncoderName)) {
            if (output.usingCudaInterop()) {
                std::cout << std::format("NVENC output '{}' is encoded straight from the GPU's memory.\n", identifier) << std::flush;
            }
            else if (output.usingNvencHardwareFrames()) {
                std::cout << std::format("NVENC output '{}' using CUDA hardware-frame pipeline with OpenGL readback.\n", identifier) << std::flush;
            }
            else if (output.nvencHardwareFramesRequested()) {
                std::cout << std::format("NVENC output '{}' could not use CUDA hardware-frame pipeline; falling back to software-frame NVENC input with OpenGL readback.\n", identifier) << std::flush;
            }
            else {
                std::cout << std::format("NVENC output '{}' using software-frame NVENC input with OpenGL readback.\n", identifier) << std::flush;
            }
        }
    }

    // Frames that NVENC takes straight from the GPU's memory are encoded without a readback anyway.
    if (job.noReadback && !job.noEncode && std::ranges::all_of(windowOutputs, [](const CSlice::SliceCaptureOutput &output) {
            return !output.active() || output.usingCudaInterop();
        })) {
        job.noReadback = false;
    }
}

} // namespace

bool CSlice::Node::isNodeMode(int argc, char **argv)
{
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--node" || arg == "-left" || arg == "-right" || arg == "-out") {
            return true;
        }
    }
    return false;
}

int CSlice::Node::run(int argc, char **argv)
{
    std::vector<std::string> rawArguments(argv + 1, argv + argc);
    rawArguments.erase(std::remove(rawArguments.begin(), rawArguments.end(), "--node"), rawArguments.end());

    job = parseSliceArguments(rawArguments);
    normalizeVideoFrameRange(job);
    currentFrameIndex = job.start;
    totalFrames = expectedFrameCount(job);
    capturedFrames = 0;
    renderedFrames = 0;
    releasedFrames = 0;
    lastReportedLoadedFrames = -1;
    lastReportedRenderedFrames = -1;
    lastProgressReportTime = -1.0;
    shouldCapture = false;
    receivedTerminate = false;
    outputMissing = false;
    externalConnected = false;
    pauseRequested = false;
    loaderPauseApplied = false;
    movieOutput = CSlice::isMovieCodec(CSlice::codecIdFromName(job.encoding.codec));
    if (!job.outputs.empty()) {
        movieOutput = std::any_of(job.outputs.begin(), job.outputs.end(), [](const auto &outputSpec) {
            return CSlice::isMovieCodec(CSlice::codecIdFromName(encodingForOutput(outputSpec.first).codec));
        });
    }

    std::cout << "C-Slice node mode\n";
    std::cout << "FFmpeg " << CSlice::FFmpegProbe::versionString().toStdString() << "\n";
    std::cout << "Mapping: " << mappingModeString(job.mappingMode)
              << ", radius: " << job.surfaceRadius << " cm"
              << ", FOV: " << job.surfaceFov << " deg"
              << ", codec: " << job.encoding.codec << "\n";
    std::cout << "Input type: " << inputTypeString(job.inputType) << "\n";
    std::cout << "Layers: left " << (job.inputType == SliceInputType::Video ? "Video" : "Image");
    if (!job.right.empty()) {
        std::cout << ", right " << (job.inputType == SliceInputType::Video ? "Video" : "Image");
    }
    std::cout << ", loading threads " << job.imageBufferingThreadCount
              << ", capture GPU slots " << job.captureGpuSlots
              << "\n";
    std::cout << "Frames: " << job.start << " -> " << job.stop << " step " << job.steps << "\n";

    if (job.verifyOnly) {
        return verifySliceInputs() ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    for (const auto &[identifier, path] : job.outputs) {
        const std::string &codec = encodingForOutput(identifier).codec;
        if (!job.noEncode && CSlice::codecIdFromName(codec) == AV_CODEC_ID_NONE) {
            reportCriticalError(std::format("Output '{}': codec '{}' is not supported", identifier, codec));
            return EXIT_FAILURE;
        }
    }

    startCommandInputThread();

    std::vector<std::string> sgctArgs = sgctArguments(job);
    sgct::Configuration config = sgct::parseArguments(sgctArgs);
    if (config.showHelpText.value_or(false)) {
        std::cout << sgct::helpMessage() << "\n";
        return EXIT_SUCCESS;
    }
    sgct::config::Cluster cluster;
    if (job.mappingMode == MappingMode::Flat) {
        int width = 0;
        int height = 0;
        std::string error;
        if (!flatOutputResolution(job, width, height, error)) {
            reportCriticalError(std::format("Failed to determine flat output size: {}", error), job.left);
            return EXIT_FAILURE;
        }
        std::cout << std::format("Flat output matches input: {}x{}\n", width, height) << std::flush;
        cluster = buildFlatCluster(width, height);
    }
    else {
        if (!config.configFilename) {
            std::cerr << "C-Slice node mode requires an SGCT JSON configuration via --config or -config.\n";
            return EXIT_FAILURE;
        }

        try {
            cluster = sgct::loadCluster(config.configFilename);
        }
        catch (const std::runtime_error &e) {
            std::cerr << e.what() << "\n";
            return EXIT_FAILURE;
        }
        if (!cluster.success) {
            std::cerr << "Failed to load SGCT configuration: " << *config.configFilename << "\n";
            return EXIT_FAILURE;
        }
    }
    keepOnlyRequestedOutputWindows(cluster);
    ensureSafeViewportUsers(cluster);
    applyNodeModeClusterDefaults(cluster);
    configureCsliceWarping(cluster);

    sgct::Engine::Callbacks callbacks;
    callbacks.preWindow = preWindow;
    callbacks.initOpenGL = initOpenGL;
    callbacks.preSync = preSync;
    callbacks.postSyncPreDraw = postSyncPreDraw;
    callbacks.draw = draw;
    callbacks.postDraw = postDraw;
    callbacks.cleanup = cleanup;
    callbacks.encode = encode;
    callbacks.decode = decode;
    callbacks.keyboard = keyboard;
    callbacks.externalDecode = externalDecode;
    callbacks.externalStatus = externalStatus;

    try {
        sgct::Engine::create(cluster, callbacks, config);
        sgct::Engine::instance().setCaptureFromBackBuffer(false);

        if (!prepareSliceLoader()) {
            std::cerr << "Left/input media is required.\n";
            return EXIT_FAILURE;
        }

        // Re-clamp totalFrames to the loader's actual minimum across all sources.
        // This matters for stereo video when the right clip is shorter than the left.
        if (sliceLoader) {
            const int loaderTotal = sliceLoader->totalFrameCount();
            if (loaderTotal > 0) {
                totalFrames = std::min(totalFrames, loaderTotal);
            }
        }

        initializeEncoders();
    }
    catch (const std::runtime_error &e) {
        sgct::Log::Error(e.what());
        diagnostics::stop();
        sgct::Engine::destroy();
        return EXIT_FAILURE;
    }

    startTime = sgct::time();
    sgct::Engine::instance().exec();
    diagnostics::stop();
    sgct::Engine::destroy();
    return receivedTerminate || outputMissing ? EXIT_FAILURE : EXIT_SUCCESS;
}
