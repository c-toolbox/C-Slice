/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "sliceimageloader.h"
#include "worksignal.h"

#include "utils/imagesequenceutils.h"
#include "utils/pathstrings.h"

#include <sgct/opengl.h>

#include <QString>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <format>
#include <iostream>
#include <limits>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

// Asks the OS to cancel the synchronous I/O (CreateFile/ReadFile behind fopen/fread) that
// the given thread is currently blocked in. Returns true if an operation was cancelled;
// false when the thread had no pending I/O (e.g. it is decoding) or on other platforms.
bool cancelPendingThreadIo(std::thread &thread)
{
#ifdef _WIN32
    if (!thread.joinable()) {
        return false;
    }
    return CancelSynchronousIo(static_cast<HANDLE>(thread.native_handle())) != FALSE;
#else
    (void)thread;
    return false;
#endif
}

// Whether the volume or network share holding the file answers. A missing file or folder on a
// reachable share is a real error, but when not even the share's root can be listed (a
// disconnected or hung share, an unplugged drive) the file may well be there once it is back.
bool shareReachable(const std::filesystem::path &file)
{
    std::error_code absoluteError;
    std::filesystem::path folder = std::filesystem::absolute(file, absoluteError).parent_path();
    if (absoluteError || folder.empty()) {
        return true;
    }
    while (!folder.empty()) {
        std::error_code error;
        if (std::filesystem::is_directory(folder, error) && !error) {
            return true;
        }
        const std::filesystem::path parent = folder.parent_path();
        // "\\server\share" -> "\\server" is no folder of its own; nor is anything above a root.
        if (parent == folder || parent == folder.root_name()) {
            break;
        }
        folder = parent;
    }
    return false;
}

struct VerificationFileSize {
    std::uintmax_t bytes = 0;
    bool known = false;
};

struct GlPixelFormat {
    unsigned int internalFormat = GL_RGB8;
    unsigned int format = GL_RGB;
};

GlPixelFormat glPixelFormat(CSlice::Wuffs::Image::PixelDataFormat format)
{
    switch (format) {
        case CSlice::Wuffs::Image::PixelDataFormat::Gray8:
            return { GL_R8, GL_RED };
        case CSlice::Wuffs::Image::PixelDataFormat::Rgb8:
            return { GL_RGB8, GL_RGB };
        case CSlice::Wuffs::Image::PixelDataFormat::Bgr8:
            return { GL_RGB8, GL_BGR };
        case CSlice::Wuffs::Image::PixelDataFormat::Rgba8:
            return { GL_RGBA8, GL_RGBA };
        case CSlice::Wuffs::Image::PixelDataFormat::Bgra8:
            return { GL_RGBA8, GL_BGRA };
    }
    return { GL_RGB8, GL_RGB };
}

std::string formatFileSize(std::uintmax_t bytes)
{
    constexpr std::uintmax_t KiB = 1024;
    constexpr std::uintmax_t MiB = KiB * 1024;
    if (bytes >= MiB) {
        return std::format("{:.1f} MiB", static_cast<double>(bytes) / static_cast<double>(MiB));
    }
    if (bytes >= KiB) {
        return std::format("{:.1f} KiB", static_cast<double>(bytes) / static_cast<double>(KiB));
    }
    return std::format("{} bytes", bytes);
}

bool isSmallerByPercent(std::uintmax_t bytes, std::uintmax_t referenceBytes, int percent)
{
    if (percent <= 0 || referenceBytes == 0 || bytes >= referenceBytes) {
        return false;
    }
    const double ratio = static_cast<double>(bytes) / static_cast<double>(referenceBytes);
    return ratio <= (1.0 - static_cast<double>(percent) / 100.0);
}

} // namespace

namespace CSlice {

SliceImageLoader::~SliceImageLoader()
{
    cleanup();
}

void SliceImageLoader::configureBudgets(int loadingThreadCount)
{
    m_loadingThreadCount = std::clamp(loadingThreadCount, 1, 64);
    m_effectiveLoadingThreadCount = m_loadingThreadCount;
}

bool SliceImageLoader::setWorkSignal(WorkSignal *signal)
{
    m_workSignal = signal;
    return true;
}

bool SliceImageLoader::addSource(const SourceOptions &sourceOptions,
                            const RenderOptions &renderOptions,
                            std::string *errorMessage)
{
    if (sourceOptions.input.empty()) {
        if (errorMessage) {
            *errorMessage = "Layer input path is empty";
        }
        return false;
    }

    SourceState source;
    if (!configureSourceState(source, sourceOptions, errorMessage)) {
        return false;
    }

    source.identifier = sourceOptions.identifier;
    source.renderOptions = renderOptions;
    applyRenderOptions(source.currentLayer, renderOptions);

    {
        std::lock_guard lock(m_mutex);
        source.frames = buildFrameList(sourceOptions, errorMessage);
        if (source.frames.empty()) {
            if (errorMessage && errorMessage->empty()) {
                *errorMessage = "No input frames were found";
            }
            return false;
        }
        m_sources.push_back(std::move(source));
    }

    return true;
}

void SliceImageLoader::startLoading()
{
    startWorkers();
    scheduleFrames();
}

void SliceImageLoader::setPaused(bool paused)
{
    {
        std::lock_guard lock(m_mutex);
        if (m_paused == paused) {
            return;
        }
        m_paused = paused;
        if (!m_paused) {
            m_failures.clear();
            // A failed frame was never read again, so resuming after "Pause on image error"
            // waited for it forever. Resuming now retries it (e.g. once a share is back).
            for (SourceState &source : m_sources) {
                for (FrameSlot &frame : source.frames) {
                    if (frame.failed && !(m_releasedFrameSequenceIndex && frame.sequenceIndex <= *m_releasedFrameSequenceIndex)) {
                        frame.failed = false;
                        frame.error.clear();
                        // Scheduling continues after the current frame; step back to this one.
                        m_nextScheduleSequenceIndex = std::min(m_nextScheduleSequenceIndex, frame.sequenceIndex);
                    }
                }
            }
        }
    }
    if (!paused) {
        scheduleFrames();
    }
}

void SliceImageLoader::resetLoadingFromFrame(int frameIndex)
{
    {
        std::lock_guard lock(m_mutex);
        m_currentFrameIndex = frameIndex;
        if (const std::optional<std::size_t> sequenceIndex = sequenceIndexForFrameLocked(frameIndex)) {
            m_currentFrameSequenceIndex = *sequenceIndex;
            m_nextScheduleSequenceIndex = *sequenceIndex;
            if (*sequenceIndex == 0) {
                m_releasedFrameSequenceIndex.reset();
            }
            else {
                m_releasedFrameSequenceIndex = *sequenceIndex - 1u;
            }
        }

        m_failures.clear();
        for (SourceState &source : m_sources) {
            source.loadedFrameCount = 0;
            for (FrameSlot &frame : source.frames) {
                if (m_releasedFrameSequenceIndex && frame.sequenceIndex <= *m_releasedFrameSequenceIndex && frame.loadedOnce) {
                    ++source.loadedFrameCount;
                    continue;
                }
                clearFrameStateLocked(frame);
            }
        }
        for (FrameTexture &texture : m_textures) {
            texture.assigned = false;
        }
    }

    for (const std::unique_ptr<LoaderSlot> &slot : m_loaderSlots) {
        std::lock_guard slotLock(slot->mutex);
        if (slot->state == LoaderSlotState::DecodeQueued || slot->state == LoaderSlotState::Decoded) {
            slot->state = LoaderSlotState::Idle;
        }
    }

    scheduleFrames();
}

void SliceImageLoader::initializeGL()
{
    ensureGlResources();
    scheduleFrames();
}

void SliceImageLoader::update(bool updateRendering)
{
    (void)updateRendering;
    scheduleFrames();
}

void SliceImageLoader::uploadPendingTextures(int frameIndex, bool forceCurrentFrame)
{
    ensureGlResources();
    {
        std::lock_guard lock(m_mutex);
        m_currentFrameIndex = frameIndex;
        if (const std::optional<std::size_t> sequenceIndex = sequenceIndexForFrameLocked(frameIndex)) {
            m_currentFrameSequenceIndex = *sequenceIndex;
            m_nextScheduleSequenceIndex = std::max(m_nextScheduleSequenceIndex, *sequenceIndex);
        }
    }

    (void)forceCurrentFrame;
    uploadDecodedSlots(frameIndex);
    scheduleFrames();
}

void SliceImageLoader::advanceFrames()
{
    int nextFrame = 0;
    {
        std::lock_guard lock(m_mutex);
        nextFrame = m_currentFrameIndex + 1;
    }
    showFrame(nextFrame);
}

bool SliceImageLoader::showFrame(int frameIndex, bool allowFailedFrames)
{
    uploadPendingTextures(frameIndex, true);

    bool allReady = true;
    {
        std::lock_guard lock(m_mutex);
        m_currentFrameIndex = frameIndex;
        if (const std::optional<std::size_t> sequenceIndex = sequenceIndexForFrameLocked(frameIndex)) {
            m_currentFrameSequenceIndex = *sequenceIndex;
            // Not the frame after it: with few loader threads, the image for the other eye may not
            // have been scheduled yet.
            m_nextScheduleSequenceIndex = std::max(m_nextScheduleSequenceIndex, *sequenceIndex);
        }

        for (std::size_t sourceIndex = 0; sourceIndex < m_sources.size(); ++sourceIndex) {
            SourceState &source = m_sources[sourceIndex];
            FrameSlot *frame = frameForIndex(source, frameIndex);
            if (!frame) {
                allReady = false;
                continue;
            }

            if (frame->failed && allowFailedFrames) {
                applyRenderOptions(source.currentLayer, source.renderOptions);
                continue;
            }

            const FrameTexture *texture = textureOfFrameLocked(sourceIndex, *frame);
            if (frame->failed || !frame->uploaded || !texture) {
                frame->uploaded = false;
                frame->textureId = 0;
                allReady = false;
                continue;
            }

            applyRenderOptions(source.currentLayer, source.renderOptions);
            source.currentLayer.textureId = texture->id;
            source.currentLayer.width = texture->width;
            source.currentLayer.height = texture->height;
            source.currentLayer.textureReady = true;
        }
    }

    scheduleFrames();
    return allReady && !m_sources.empty();
}

void SliceImageLoader::releaseFrame(int frameIndex)
{
    {
        std::lock_guard lock(m_mutex);
        if (const std::optional<std::size_t> sequenceIndex = sequenceIndexForFrameLocked(frameIndex)) {
            releaseFramesUpToSequenceIndexLocked(*sequenceIndex);
        }
    }
    scheduleFrames();
}

void SliceImageLoader::cleanup()
{
    stopWorkers();

    for (const std::unique_ptr<LoaderSlot> &slot : m_loaderSlots) {
        if (slot->uploadFence) {
            glDeleteSync(slot->uploadFence);
            slot->uploadFence = nullptr;
        }
        if (slot->pbo != 0) {
            glDeleteBuffers(1, &slot->pbo); // also unmaps it
            slot->pbo = 0;
        }
    }

    std::lock_guard lock(m_mutex);
    for (const FrameTexture &texture : m_textures) {
        glDeleteTextures(1, &texture.id);
    }
    m_textures.clear();
    m_loaderSlots.clear();
    m_sources.clear();
    m_failures.clear();
    m_currentFrameSequenceIndex = 0;
    m_releasedFrameSequenceIndex.reset();
    m_nextScheduleSequenceIndex = 0;
}

bool SliceImageLoader::empty() const
{
    std::lock_guard lock(m_mutex);
    return m_sources.empty();
}

bool SliceImageLoader::ready() const
{
    std::lock_guard lock(m_mutex);
    if (m_sources.empty()) {
        return false;
    }
    return std::ranges::all_of(m_sources, [](const SourceState& source) {
        return source.currentLayer.textureReady && source.currentLayer.textureId != 0;
    });
}

int SliceImageLoader::layerCount() const
{
    std::lock_guard lock(m_mutex);
    return static_cast<int>(m_sources.size());
}

const SliceLayer* SliceImageLoader::layer(int index) const
{
    std::lock_guard lock(m_mutex);
    if (index < 0 || index >= static_cast<int>(m_sources.size())) {
        return nullptr;
    }
    return &m_sources[static_cast<std::size_t>(index)].currentLayer;
}

const SliceLayer* SliceImageLoader::layerForEye(bool rightEye) const
{
    return currentLayerForEye(rightEye);
}

int SliceImageLoader::currentFrameIndex(bool rightEye) const
{
    (void)rightEye;
    std::lock_guard lock(m_mutex);
    return m_currentFrameIndex;
}

int SliceImageLoader::loadedFrameCount() const
{
    std::lock_guard lock(m_mutex);
    if (m_sources.empty()) {
        return 0;
    }
    return std::ranges::min(m_sources, {}, &SourceState::loadedFrameCount).loadedFrameCount;
}

int SliceImageLoader::totalFrameCount() const
{
    std::lock_guard lock(m_mutex);
    return m_sources.empty() ? 0 : m_sources.front().totalFrameCount;
}

int SliceImageLoader::effectiveLoadingThreadCount() const
{
    std::lock_guard lock(m_mutex);
    return m_effectiveLoadingThreadCount;
}

std::optional<SliceImageLoader::VerificationError> SliceImageLoader::takeFirstFailure()
{
    std::lock_guard lock(m_mutex);
    if (m_failures.empty()) {
        return std::nullopt;
    }

    VerificationError failure = std::move(m_failures.front());
    m_failures.pop_front();
    return failure;
}

std::vector<std::string> SliceImageLoader::takeLogMessages()
{
    std::lock_guard lock(m_diagnosticsMutex);
    std::vector<std::string> messages(std::make_move_iterator(m_logMessages.begin()), std::make_move_iterator(m_logMessages.end()));
    m_logMessages.clear();
    return messages;
}

std::string SliceImageLoader::takeThroughputReport()
{
    ThroughputStats stats;
    {
        std::lock_guard lock(m_diagnosticsMutex);
        stats = m_throughput;
        m_throughput = ThroughputStats{};
    }

    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - stats.since).count();
    const int images = stats.decodedImages + stats.failedImages;
    if (seconds <= 0.0) {
        return {};
    }
    const double megabytes = static_cast<double>(stats.bytes) / (1024.0 * 1024.0);
    return std::format("LoadThroughput {:.1f}s images {} failed {} | {:.1f} images/s {:.1f} MB/s avg {:.1f} MB | read avg {:.0f} ms max {:.0f} ms | decode avg {:.0f} ms max {:.0f} ms | slowest read {}",
        seconds,
        images,
        stats.failedImages,
        images / seconds,
        megabytes / seconds,
        images > 0 ? megabytes / images : 0.0,
        images > 0 ? stats.readMs / images : 0.0,
        stats.maxReadMs,
        images > 0 ? stats.decodeMs / images : 0.0,
        stats.maxDecodeMs,
        stats.slowestReadPath.empty() ? std::string("-") : pathToUtf8(stats.slowestReadPath.filename()));
}

std::vector<std::string> SliceImageLoader::stallDiagnostics() const
{
    const auto now = std::chrono::steady_clock::now();
    const auto slotStateName = [](LoaderSlotState state) {
        switch (state) {
        case LoaderSlotState::Idle: return "Idle";
        case LoaderSlotState::DecodeQueued: return "DecodeQueued";
        case LoaderSlotState::Decoding: return "Decoding";
        case LoaderSlotState::Decoded: return "Decoded(waiting for upload)";
        case LoaderSlotState::Uploading: return "Uploading";
        case LoaderSlotState::Stopping: return "Stopping";
        }
        return "?";
    };
    std::vector<std::string> lines;
    std::lock_guard lock(m_mutex);
    lines.push_back(std::format("LoaderState currentFrame {} currentSeq {} nextScheduleSeq {} releasedSeq {} paused {} stopping {} slots {}",
        m_currentFrameIndex,
        m_currentFrameSequenceIndex,
        m_nextScheduleSequenceIndex,
        m_releasedFrameSequenceIndex ? std::to_string(*m_releasedFrameSequenceIndex) : std::string("none"),
        m_paused,
        m_stopping,
        m_loaderSlots.size()));

    for (const SourceState &source : m_sources) {
        const FrameSlot *frame = frameForIndex(source, m_currentFrameIndex);
        lines.push_back(std::format("LoaderSource {} loaded {}/{} tracked {} | current frame {}: {}",
            source.identifier,
            source.loadedFrameCount,
            source.totalFrameCount,
            source.frames.size(),
            m_currentFrameIndex,
            frame
                ? std::format("queued {} decoding {} decoded {} uploaded {} failed {} texture {} {}",
                      frame->queued, frame->decoding, frame->decoded, frame->uploaded, frame->failed, frame->textureId,
                      pathToUtf8(frame->path.filename()))
                : std::string("not tracked")));
    }

    for (std::size_t i = 0; i < m_loaderSlots.size(); ++i) {
        const LoaderSlot &slot = *m_loaderSlots[i];
        std::lock_guard slotLock(slot.mutex);
        lines.push_back(std::format("LoaderSlot {} {} for {:.1f}s decodes {} | image src {} frame {} {}",
            i,
            slotStateName(slot.state),
            std::chrono::duration<double>(now - slot.stateSince).count(),
            slot.completedDecodes,
            slot.buffer.sourceIndex,
            slot.buffer.frameIndex,
            slot.buffer.path.empty() ? std::string("-") : pathToUtf8(slot.buffer.path.filename())));
    }
    for (std::size_t i = 0; i < m_textures.size(); ++i) {
        const FrameTexture &texture = m_textures[i];
        lines.push_back(std::format("LoaderTexture {} {} {}",
            i,
            textureInUseLocked(texture) ? "in use" : "free",
            texture.assigned ? std::format("src {} frame {}", texture.sourceIndex, texture.frameIndex) : std::string("-")));
    }
    return lines;
}

void SliceImageLoader::applyRenderOptions(SliceLayer &layer, const RenderOptions &options)
{
    layer.gridMode = options.gridMode;
    layer.stereoMode = options.stereoMode;
    layer.alpha = std::clamp(options.alpha, 0.f, 1.f);
    layer.flipY = options.flipY;
    layer.rotate = options.rotate;
    layer.translate = options.translate;
    layer.roiEnabled = options.roiEnabled;
    layer.roi = options.roi;
    layer.planeAzimuth = options.planeAzimuth;
    layer.planeElevation = options.planeElevation;
    layer.planeRoll = options.planeRoll;
    layer.planeDistance = options.planeDistance;
    layer.planeHorizontal = options.planeHorizontal;
    layer.planeVertical = options.planeVertical;
    layer.planeWidth = options.planeWidth;
    layer.planeHeight = options.planeHeight;
    layer.planeAspectRatio = options.planeAspectRatio;
}

std::deque<SliceImageLoader::FrameSlot> SliceImageLoader::buildFrameList(const SourceOptions &sourceOptions, std::string *errorMessage)
{
    SourceState source;
    if (!configureSourceState(source, sourceOptions, errorMessage)) {
        return {};
    }

    std::deque<FrameSlot> frames;
    if (!sourceOptions.validateSequenceFrames) {
        frames.push_back(buildFrameSlot(source, 0));
        return frames;
    }

    for (int index = 0; index < source.totalFrameCount; ++index) {
        frames.push_back(buildFrameSlot(source, static_cast<std::size_t>(index)));
    }

    return frames;
}

bool SliceImageLoader::configureSourceState(SourceState &source, const SourceOptions &sourceOptions, std::string *errorMessage)
{
    const int start = sourceOptions.start;
    const int stop = sourceOptions.stop;
    const int step = std::max(1, sourceOptions.step);
    const QString inputPath = pathToQString(sourceOptions.input);
    const ImageSequenceScanResult sequenceInfo = ImageSequenceUtils::parseImageSequencePattern(inputPath, false);
    const QString stem = pathToQString(sourceOptions.input.stem());
    const int digitCount = sequenceInfo.ok
        ? sequenceInfo.digitCount
        : ImageSequenceUtils::trailingDigitCount(stem);
    const bool sequence = start != stop;

    if (sequence && digitCount <= 0) {
        if (errorMessage) {
            *errorMessage = std::format("Input '{}' does not end with numbered frame digits", pathToUtf8(sourceOptions.input));
        }
        return false;
    }

    source.input = sourceOptions.input;
    source.start = start;
    source.stop = stop;
    source.step = step;
    source.direction = stop >= start ? 1 : -1;
    source.sequence = sequence;
    source.digitCount = digitCount;
    source.totalFrameCount = ImageSequenceUtils::expectedFrameCount(start, stop, step);

    if (!sequence) {
        source.totalFrameCount = 1;
        return true;
    }

    source.directory = pathToQString(sourceOptions.input.parent_path());
    source.prefix = sequenceInfo.ok
        ? sequenceInfo.prefix
        : stem.left(stem.size() - digitCount);
    source.suffix = sequenceInfo.ok
        ? sequenceInfo.suffix
        : pathToQString(sourceOptions.input.extension()).remove(0, sourceOptions.input.extension().empty() ? 0 : 1);

    if (!sourceOptions.validateSequenceFrames) {
        return true;
    }

    const std::vector<ImageSequenceFrameInfo> resolvedFrames = ImageSequenceUtils::collectImageSequenceFrames(inputPath);
    for (const ImageSequenceFrameInfo &frame : resolvedFrames) {
        source.resolvedFramePaths.emplace(frame.frameIndex, pathFromQString(frame.path));
    }

    for (int sequenceIndex = 0; sequenceIndex < source.totalFrameCount; ++sequenceIndex) {
        const int frameIndex = frameIndexAt(source, static_cast<std::size_t>(sequenceIndex));
        if (!source.resolvedFramePaths.contains(frameIndex)) {
            if (errorMessage) {
                *errorMessage = std::format("Missing input frame {} for '{}'", frameIndex, pathToUtf8(sourceOptions.input));
            }
            return false;
        }
    }

    return true;
}

int SliceImageLoader::frameIndexAt(const SourceState &source, std::size_t sequenceIndex)
{
    if (!source.sequence) {
        return source.start;
    }
    const int offset = static_cast<int>(sequenceIndex) * source.step * source.direction;
    return source.start + offset;
}

SliceImageLoader::FrameSlot SliceImageLoader::buildFrameSlot(const SourceState &source, std::size_t sequenceIndex)
{
    FrameSlot frame;
    frame.sequenceIndex = sequenceIndex;
    frame.frameIndex = frameIndexAt(source, sequenceIndex);
    if (source.sequence) {
        const auto it = source.resolvedFramePaths.find(frame.frameIndex);
        frame.path = it != source.resolvedFramePaths.end()
            ? it->second
            : pathFromQString(ImageSequenceUtils::buildFramePath(source.directory, source.prefix, source.digitCount, source.suffix, frame.frameIndex));
    }
    else {
        frame.path = source.input;
    }
    return frame;
}

SliceImageLoader::FrameSlot* SliceImageLoader::ensureFrameForSequenceIndex(SourceState &source, std::size_t sequenceIndex)
{
    if (sequenceIndex >= static_cast<std::size_t>(std::max(0, source.totalFrameCount))) {
        return nullptr;
    }

    auto it = std::ranges::find(source.frames, sequenceIndex, &FrameSlot::sequenceIndex);
    if (it != source.frames.end()) {
        return &*it;
    }

    source.frames.push_back(buildFrameSlot(source, sequenceIndex));
    return &source.frames.back();
}

std::optional<std::size_t> SliceImageLoader::sequenceIndexForFrame(const SourceState &source, int frameIndex)
{
    if (source.totalFrameCount <= 0) {
        return std::nullopt;
    }
    if (!source.sequence) {
        return std::size_t{ 0 };
    }

    const int distance = (frameIndex - source.start) * source.direction;
    if (distance < 0 || distance % source.step != 0) {
        return std::nullopt;
    }

    const std::size_t index = static_cast<std::size_t>(distance / source.step);
    if (index >= static_cast<std::size_t>(source.totalFrameCount)) {
        return std::nullopt;
    }
    return index;
}

SliceImageLoader::VerificationResult SliceImageLoader::verifySource(const SourceOptions &sourceOptions,
    int threadCount,
    VerificationProgressCallback progressCallback,
    void *progressUserData,
    int sizeWarningPercent)
{
    VerificationResult result;
    std::string error;
    std::deque<FrameSlot> frames = buildFrameList(sourceOptions, &error);
    if (frames.empty()) {
        result.error.path = sourceOptions.input;
        result.error.message = error.empty() ? "No input frames were found" : std::move(error);
        result.errors.push_back(result.error);
        return result;
    }

    result.totalFrames = static_cast<int>(frames.size());
    const int warningPercent = std::clamp(sizeWarningPercent, 0, 100);
    std::vector<VerificationFileSize> fileSizes(frames.size());

    // The images are decoded on several threads. The results are used below in the order of the frames.
    struct CheckedImage {
        int width = 0;
        int height = 0;
        std::string error;
        bool done = false;
    };
    std::vector<CheckedImage> images(frames.size());
    std::mutex imagesMutex;
    std::condition_variable imageDone;
    std::atomic<std::size_t> nextImage = 0;
    const auto checkImages = [&]() {
        Wuffs::DecodeContext context;
        context.checkChecksums = true;
        Wuffs::Image decoded;
        for (std::size_t index = nextImage++; index < images.size(); index = nextImage++) {
            const std::filesystem::path &path = frames[index].path;
            std::error_code fileSizeError;
            const std::uintmax_t fileSize = std::filesystem::file_size(path, fileSizeError);
            if (!fileSizeError) {
                fileSizes[index] = { fileSize, true };
            }

            CheckedImage image;
            try {
                if (Wuffs::decodeFile(path, decoded, context, &image.error)) {
                    image.width = decoded.width;
                    image.height = decoded.height;
                }
                else if (image.error.empty()) {
                    image.error = "Could not decode image";
                }
            }
            catch (const std::exception &exception) {
                image.error = std::format("Could not decode image: {}", exception.what());
            }
            image.done = true;
            {
                std::lock_guard lock(imagesMutex);
                images[index] = std::move(image);
            }
            imageDone.notify_one();
        }
    };
    std::vector<std::jthread> workers;
    for (std::size_t i = std::min(images.size(), static_cast<std::size_t>(std::max(1, threadCount))); i > 0; --i) {
        workers.emplace_back(checkImages);
    }

    bool haveReferenceDimensions = false;
    for (std::size_t frameIndex = 0; frameIndex < frames.size(); ++frameIndex) {
        const FrameSlot &frame = frames[frameIndex];
        CheckedImage &image = images[frameIndex];
        {
            std::unique_lock lock(imagesMutex);
            imageDone.wait(lock, [&image]() { return image.done; });
        }

        if (!image.error.empty()) {
            VerificationError verificationError;
            verificationError.path = frame.path;
            verificationError.message = std::move(image.error);
            if (result.errors.empty()) {
                result.error = verificationError;
            }
            result.errors.push_back(std::move(verificationError));
            ++result.verifiedFrames;
            if (progressCallback) {
                progressCallback(result.verifiedFrames, result.totalFrames, result.width, result.height, progressUserData);
            }
            continue;
        }

        if (!haveReferenceDimensions) {
            result.width = image.width;
            result.height = image.height;
            haveReferenceDimensions = true;
        }
        else if (image.width != result.width || image.height != result.height) {
            VerificationError verificationError;
            verificationError.path = frame.path;
            verificationError.message = std::format("Image dimensions {}x{} do not match expected {}x{}", image.width, image.height, result.width, result.height);
            if (result.errors.empty()) {
                result.error = verificationError;
            }
            result.errors.push_back(std::move(verificationError));
        }

        ++result.verifiedFrames;
        if (progressCallback) {
            progressCallback(result.verifiedFrames, result.totalFrames, result.width, result.height, progressUserData);
        }
    }

    if (warningPercent > 0 && frames.size() >= 2) {
        for (std::size_t index = 0; index < frames.size(); ++index) {
            if (!fileSizes[index].known) {
                continue;
            }

            std::uintmax_t referenceBytes = 0;
            if (index > 0 && fileSizes[index - 1].known && isSmallerByPercent(fileSizes[index].bytes, fileSizes[index - 1].bytes, warningPercent)) {
                referenceBytes = std::max(referenceBytes, fileSizes[index - 1].bytes);
            }
            if (index + 1 < frames.size() && fileSizes[index + 1].known && isSmallerByPercent(fileSizes[index].bytes, fileSizes[index + 1].bytes, warningPercent)) {
                referenceBytes = std::max(referenceBytes, fileSizes[index + 1].bytes);
            }

            if (referenceBytes > 0) {
                VerificationError warning;
                warning.path = frames[index].path;
                warning.message = std::format("Image file is at least {}% smaller than a neighboring file ({} vs {})",
                    warningPercent,
                    formatFileSize(fileSizes[index].bytes),
                    formatFileSize(referenceBytes));
                result.warnings.push_back(std::move(warning));
            }
        }
    }

    result.ok = result.errors.empty();
    return result;
}

void SliceImageLoader::startWorkers()
{
    std::lock_guard lock(m_mutex);
    if (!m_loaderSlots.empty()) {
        return;
    }

    m_stopping = false;
    const int slotCount = std::max(1, m_effectiveLoadingThreadCount);
    m_loaderSlots.reserve(static_cast<std::size_t>(slotCount));
    for (int i = 0; i < slotCount; ++i) {
        auto slot = std::make_unique<LoaderSlot>();
        m_loaderSlots.push_back(std::move(slot));
    }

    for (std::size_t i = 0; i < m_loaderSlots.size(); ++i) {
        m_loaderSlots[i]->worker = std::thread(&SliceImageLoader::workerLoop, this, i);
    }
}

void SliceImageLoader::stopWorkers()
{
    {
        std::lock_guard lock(m_mutex);
        m_stopping = true;
    }

    for (const std::unique_ptr<LoaderSlot> &slot : m_loaderSlots) {
        {
            std::lock_guard slotLock(slot->mutex);
            slot->stopping = true;
            slot->state = LoaderSlotState::Stopping;
        }
        slot->workAvailable.notify_all();
    }

    // A worker blocked on an unresponsive network share would make join() hang forever and
    // the node could never exit. Keep cancelling its pending I/O (it may move on to the next
    // blocking call) until it notices `stopping` and returns, for a bounded time.
    const auto cancelDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    for (const std::unique_ptr<LoaderSlot> &slot : m_loaderSlots) {
        while (slot->worker.joinable() && !slot->exited && std::chrono::steady_clock::now() < cancelDeadline) {
            cancelPendingThreadIo(slot->worker);
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }

    for (const std::unique_ptr<LoaderSlot> &slot : m_loaderSlots) {
        if (slot->worker.joinable()) {
            slot->worker.join();
        }
    }
}

std::vector<std::string> SliceImageLoader::cancelHungReads(double timeoutSeconds)
{
    std::vector<std::string> lines;
    if (timeoutSeconds <= 0.0) {
        return lines;
    }

    const auto now = std::chrono::steady_clock::now();
    const auto timeout = std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(timeoutSeconds));
    std::lock_guard lock(m_mutex);
    for (std::size_t i = 0; i < m_loaderSlots.size(); ++i) {
        LoaderSlot &slot = *m_loaderSlots[i];
        // Holding the slot mutex keeps the worker from finishing this frame and starting the
        // next read in between, so the cancel can only hit the read that is actually hung.
        std::lock_guard slotLock(slot.mutex);
        if (slot.stopping || slot.state != LoaderSlotState::Decoding) {
            continue;
        }
        if (now - slot.stateSince < timeout || now - slot.lastCancelAt < timeout) {
            continue;
        }
        if (!cancelPendingThreadIo(slot.worker)) {
            continue; // No pending I/O right now (decoding, or between calls): try next tick.
        }
        slot.ioCancelled = true;
        slot.lastCancelAt = now;
        const DecodeBuffer &buffer = slot.buffer;
        lines.push_back(std::format("ReadTimeout worker {} frame {} blocked {:.0f}s, cancelled read of {}",
            i,
            buffer.frameIndex,
            std::chrono::duration<double>(now - slot.stateSince).count(),
            pathToUtf8(buffer.path)));
    }
    return lines;
}

void SliceImageLoader::scheduleFrames()
{
    {
        std::lock_guard lock(m_mutex);
        scheduleFramesLocked();
    }

    for (const std::unique_ptr<LoaderSlot> &slot : m_loaderSlots) {
        slot->workAvailable.notify_all();
    }
}

void SliceImageLoader::scheduleFramesLocked()
{
    if (m_paused || m_stopping || m_sources.empty() || m_loaderSlots.empty()) {
        return;
    }

    for (std::size_t slotIndex = 0; slotIndex < m_loaderSlots.size(); ++slotIndex) {
        LoaderSlot &slot = *m_loaderSlots[slotIndex];
        {
            std::lock_guard slotLock(slot.mutex);
            if (slot.state != LoaderSlotState::Idle) {
                continue;
            }
        }

        const std::optional<std::pair<std::size_t, std::size_t>> job = nextFrameToScheduleLocked(slotIndex);
        if (!job) {
            continue;
        }

        SourceState &source = m_sources[job->first];
        FrameSlot *frame = frameForSequenceIndex(source, job->second);
        if (!frame) {
            continue;
        }
        std::lock_guard slotLock(slot.mutex);
        if (slot.state != LoaderSlotState::Idle) {
            continue;
        }

        DecodeBuffer &buffer = slot.buffer;
        buffer.sourceIndex = job->first;
        buffer.sequenceIndex = frame->sequenceIndex;
        buffer.frameIndex = frame->frameIndex;
        buffer.path = frame->path;

        frame->queued = true;
        frame->decoding = true;
        slot.state = LoaderSlotState::DecodeQueued;
        slot.stateSince = std::chrono::steady_clock::now();
    }
}

void SliceImageLoader::workerLoop(std::size_t workerIndex)
{
    if (workerIndex >= m_loaderSlots.size()) {
        return;
    }

    LoaderSlot &slot = *m_loaderSlots[workerIndex];
    struct ExitFlag {
        std::atomic<bool> &flag;
        ~ExitFlag() { flag = true; }
    } exitFlag{ slot.exited };

    while (true) {
        {
            std::unique_lock slotLock(slot.mutex);
            slot.workAvailable.wait(slotLock, [&slot]() {
                return slot.stopping || slot.state == LoaderSlotState::DecodeQueued;
            });
            if (slot.stopping) {
                return;
            }

            slot.state = LoaderSlotState::Decoding;
            slot.stateSince = std::chrono::steady_clock::now();
            slot.ioCancelled = false;
        }

        DecodeBuffer &buffer = slot.buffer;
        std::string error;
        bool ok = false;
        bool timedOut = false;
        // Failed reads while the folder itself was reachable; those count towards MaxReadAttempts.
        int attempt = 1;
        // While the share is unreachable the read is retried until it answers again.
        int unreachableWaits = 0;
        std::chrono::steady_clock::time_point unreachableSince{};
        std::chrono::steady_clock::time_point lastWaitLog{};
        Wuffs::DecodeContext::Timing timing;
        const auto log = [this](std::string message) {
            std::lock_guard diagnosticsLock(m_diagnosticsMutex);
            m_logMessages.push_back(std::move(message));
        };
        // Sleeps between retries; false when the loader is stopping.
        const auto waitBeforeRetry = [&slot](std::chrono::steady_clock::duration delay) {
            std::unique_lock slotLock(slot.mutex);
            slot.workAvailable.wait_for(slotLock, delay, [&slot]() { return slot.stopping; });
            if (slot.stopping) {
                return false;
            }
            // Restart the hung-read clock for the retry.
            slot.stateSince = std::chrono::steady_clock::now();
            slot.ioCancelled = false;
            return true;
        };
        while (true) {
            error.clear();
            ok = Wuffs::decodeFile(buffer.path, buffer.image, slot.decodeContext, &error);
            timing = slot.decodeContext.lastTiming;
            {
                std::lock_guard slotLock(slot.mutex);
                if (slot.stopping) {
                    return;
                }
                timedOut = !ok && slot.ioCancelled;
                slot.ioCancelled = false;
            }
            // Decoded, or read but not a valid image: retrying would not change anything.
            if (ok || timing.fileBytes > 0) {
                break;
            }

            // The file could not be read. While its share is unreachable (disconnected, or so
            // hung that the read was cancelled) wait for it to come back instead of failing.
            if (!shareReachable(buffer.path)) {
                const auto now = std::chrono::steady_clock::now();
                if (unreachableWaits == 0) {
                    unreachableSince = now;
                }
                if (unreachableWaits == 0 || now - lastWaitLog >= std::chrono::minutes(5)) {
                    lastWaitLog = now;
                    log(std::format("ReadWait worker {} frame {} source not reachable for {:.0f}s, retrying until it is: {}",
                        workerIndex, buffer.frameIndex, std::chrono::duration<double>(now - unreachableSince).count(),
                        error.empty() ? pathToUtf8(buffer.path) : error));
                }
                // 5, 10, 20, then every 30 seconds.
                const auto delay = std::min<std::chrono::steady_clock::duration>(
                    std::chrono::seconds(5) * (1 << std::min(unreachableWaits, 3)), std::chrono::seconds(30));
                ++unreachableWaits;
                if (!waitBeforeRetry(delay)) {
                    return;
                }
                continue;
            }

            if (attempt >= MaxReadAttempts) {
                break;
            }
            log(std::format("ReadRetry worker {} frame {} attempt {}/{} after {}: {}",
                workerIndex, buffer.frameIndex, attempt + 1, MaxReadAttempts,
                timedOut ? "cancelled read" : "failed read", pathToUtf8(buffer.path)));
            ++attempt;
            if (!waitBeforeRetry(std::chrono::seconds(1))) {
                return;
            }
        }
        if (ok && unreachableWaits > 0) {
            log(std::format("ReadRecovered worker {} frame {} source reachable again after {:.0f}s: {}",
                workerIndex, buffer.frameIndex,
                std::chrono::duration<double>(std::chrono::steady_clock::now() - unreachableSince).count(),
                pathToUtf8(buffer.path)));
        }
        if (timedOut) {
            error = std::format("Read timed out {} times (network share not responding?): '{}'", attempt, pathToUtf8(buffer.path));
        }

        const std::size_t sourceIndex = buffer.sourceIndex;
        const std::size_t sequenceIndex = buffer.sequenceIndex;
        const std::string errorMessage = ok ? std::string{} : (error.empty() ? "Could not decode image" : error);

        {
            std::lock_guard diagnosticsLock(m_diagnosticsMutex);
            ThroughputStats &stats = m_throughput;
            if (ok) {
                ++stats.decodedImages;
            }
            else {
                ++stats.failedImages;
            }
            stats.bytes += timing.fileBytes;
            stats.readMs += timing.readMs;
            stats.decodeMs += timing.decodeMs;
            if (timing.readMs > stats.maxReadMs) {
                stats.maxReadMs = timing.readMs;
                stats.slowestReadPath = buffer.path;
            }
            stats.maxDecodeMs = std::max(stats.maxDecodeMs, timing.decodeMs);
            if (timing.readMs >= SlowOperationMs) {
                m_logMessages.push_back(std::format("SlowRead worker {} frame {} {:.0f} ms {:.1f} MB {}",
                    workerIndex, buffer.frameIndex, timing.readMs, timing.fileBytes / (1024.0 * 1024.0), pathToUtf8(buffer.path)));
            }
            if (timing.decodeMs >= SlowOperationMs) {
                m_logMessages.push_back(std::format("SlowDecode worker {} frame {} {:.0f} ms {}",
                    workerIndex, buffer.frameIndex, timing.decodeMs, pathToUtf8(buffer.path)));
            }
            if (!ok) {
                m_logMessages.push_back(std::format("DecodeFailed worker {} frame {} after read {:.0f} ms: {}",
                    workerIndex, buffer.frameIndex, timing.readMs, errorMessage));
            }
        }

        {
            std::lock_guard slotLock(slot.mutex);
            if (slot.stopping) {
                return;
            }
            ++slot.completedDecodes;
            slot.stateSince = std::chrono::steady_clock::now();
            // After a failure there is nothing to upload: the slot returns to the pool right away.
            slot.state = ok ? LoaderSlotState::Decoded : LoaderSlotState::Idle;
        }

        {
            std::lock_guard globalLock(m_mutex);
            if (sourceIndex < m_sources.size()) {
                SourceState &source = m_sources[sourceIndex];
                FrameSlot *frame = frameForSequenceIndex(source, sequenceIndex);
                if (frame) {
                    frame->queued = false;
                    frame->decoding = false;
                    if (ok) {
                        frame->decoded = true;
                        frame->failed = false;
                        frame->error.clear();
                    }
                    else {
                        frame->decoded = false;
                        frame->failed = true;
                        frame->error = errorMessage;
                        m_failures.push_back(VerificationError{ frame->path, frame->error });
                    }
                    if (!frame->loadedOnce) {
                        source.loadedFrameCount = std::min(source.loadedFrameCount + 1, source.totalFrameCount);
                        frame->loadedOnce = true;
                    }
                }
            }
        }

        if (m_workSignal) {
            m_workSignal->notify();
        }
    }
}

void SliceImageLoader::ensureGlResources()
{
    if (m_loaderSlots.empty()) {
        startWorkers();
    }

    std::lock_guard lock(m_mutex);
    // One more than the frames in textures, for the frame that is shown until the next is ready.
    // Textures that are never needed take no memory.
    const std::size_t textureCount = m_sources.size() * (FramesInTextures + 1);
    while (m_textures.size() < textureCount) {
        FrameTexture texture;
        glGenTextures(1, &texture.id);
        glBindTexture(GL_TEXTURE_2D, texture.id);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, 0);
        m_textures.push_back(texture);
    }
}

void SliceImageLoader::uploadDecodedSlots(int frameIndex)
{
    std::vector<LoaderSlot *> decodedSlots;
    for (const std::unique_ptr<LoaderSlot> &slot : m_loaderSlots) {
        std::lock_guard slotLock(slot->mutex);
        if (slot->state == LoaderSlotState::Uploading && glClientWaitSync(slot->uploadFence, 0, 0) != GL_TIMEOUT_EXPIRED) {
            slot->state = LoaderSlotState::Idle;
            slot->stateSince = std::chrono::steady_clock::now();
        }
        if (slot->state == LoaderSlotState::Decoded) {
            decodedSlots.push_back(slot.get());
        }
    }
    std::ranges::sort(decodedSlots, {}, [](const LoaderSlot *slot) { return slot->buffer.sequenceIndex; });

    for (LoaderSlot *slot : decodedSlots) {
        const DecodeBuffer &buffer = slot->buffer;
        FrameTexture *texture = nullptr;
        bool wanted = false;
        {
            std::lock_guard lock(m_mutex);
            const FrameSlot *frame = buffer.sourceIndex < m_sources.size() ? frameForSequenceIndex(m_sources[buffer.sourceIndex], buffer.sequenceIndex) : nullptr;
            wanted = frame && !frame->uploaded && !frameReleasedLocked(buffer.sequenceIndex);
            if (wanted) {
                texture = textureForUploadLocked(buffer.sequenceIndex);
            }
        }
        if (wanted && !texture) {
            break; // the frames after this one have to wait as well
        }

        if (texture) {
            uploadBufferToTexture(*slot, *texture);

            std::lock_guard lock(m_mutex);
            texture->assigned = true;
            texture->sourceIndex = buffer.sourceIndex;
            texture->sequenceIndex = buffer.sequenceIndex;
            texture->frameIndex = buffer.frameIndex;
            SourceState &source = m_sources[buffer.sourceIndex];
            FrameSlot &frame = *frameForSequenceIndex(source, buffer.sequenceIndex);
            frame.textureId = texture->id;
            frame.uploaded = true;
            frame.decoded = true;
            frame.failed = false;
            applyRenderOptions(source.currentLayer, source.renderOptions);
            if (frame.frameIndex == frameIndex || !source.sequence) {
                source.currentLayer.textureId = texture->id;
                source.currentLayer.width = texture->width;
                source.currentLayer.height = texture->height;
                source.currentLayer.textureReady = true;
            }
        }

        std::lock_guard slotLock(slot->mutex);
        slot->state = texture ? LoaderSlotState::Uploading : LoaderSlotState::Idle;
        slot->stateSince = std::chrono::steady_clock::now();
    }
}

// Gives the slot an upload buffer that stays mapped. The worker decodes the images that follow
// straight into it.
bool SliceImageLoader::ensureUploadBuffer(LoaderSlot &slot, std::size_t bytes)
{
    if (slot.pboBytes >= bytes) {
        return true;
    }

    if (slot.pbo != 0) {
        glDeleteBuffers(1, &slot.pbo);
    }
    constexpr GLbitfield access = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    glGenBuffers(1, &slot.pbo);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, slot.pbo);
    glBufferStorage(GL_PIXEL_UNPACK_BUFFER, static_cast<GLsizeiptr>(bytes), nullptr, access | GL_CLIENT_STORAGE_BIT);
    slot.pboMemory = static_cast<unsigned char *>(glMapBufferRange(GL_PIXEL_UNPACK_BUFFER, 0, static_cast<GLsizeiptr>(bytes), access));
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    slot.pboBytes = slot.pboMemory ? bytes : 0;
    slot.buffer.image.destination = slot.pboMemory;
    slot.buffer.image.destinationBytes = slot.pboBytes;
    return slot.pboMemory != nullptr;
}

void SliceImageLoader::uploadBufferToTexture(LoaderSlot &slot, FrameTexture &texture)
{
    DecodeBuffer &buffer = slot.buffer;
    const std::size_t bytes = buffer.image.byteSize();
    const GlPixelFormat pixelFormat = glPixelFormat(buffer.image.format);

    const void *pixels = nullptr; // the start of the upload buffer
    if (!buffer.image.inDestination) {
        // The first image of this slot, or one that is larger than those before it.
        if (ensureUploadBuffer(slot, bytes)) {
            std::memcpy(slot.pboMemory, buffer.image.pixels.data(), bytes);
            std::vector<unsigned char>().swap(buffer.image.pixels);
        }
        else {
            pixels = buffer.image.pixels.data();
        }
    }
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, pixels ? 0 : slot.pbo);

    glBindTexture(GL_TEXTURE_2D, texture.id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    if (texture.width != buffer.image.width ||
        texture.height != buffer.image.height ||
        texture.format != buffer.image.format) {
        glTexImage2D(GL_TEXTURE_2D,
            0,
            pixelFormat.internalFormat,
            buffer.image.width,
            buffer.image.height,
            0,
            pixelFormat.format,
            GL_UNSIGNED_BYTE,
            nullptr);
        texture.width = buffer.image.width;
        texture.height = buffer.image.height;
        texture.format = buffer.image.format;
    }

    glTexSubImage2D(GL_TEXTURE_2D,
        0,
        0,
        0,
        buffer.image.width,
        buffer.image.height,
        pixelFormat.format,
        GL_UNSIGNED_BYTE,
        pixels);
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);

    if (slot.uploadFence) {
        glDeleteSync(slot.uploadFence);
    }
    slot.uploadFence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    glFlush();
}

void SliceImageLoader::clearFrameStateLocked(FrameSlot &frame)
{
    frame.textureId = 0;
    frame.queued = false;
    frame.decoding = false;
    frame.decoded = false;
    frame.uploaded = false;
    frame.loadedOnce = false;
    frame.failed = false;
    frame.error.clear();
}

const SliceImageLoader::FrameTexture* SliceImageLoader::textureOfFrameLocked(std::size_t sourceIndex, const FrameSlot &frame) const
{
    if (frame.textureId == 0) {
        return nullptr;
    }

    const auto it = std::ranges::find_if(m_textures, [&](const FrameTexture &texture) {
        return texture.assigned && texture.id == frame.textureId &&
            texture.sourceIndex == sourceIndex && texture.sequenceIndex == frame.sequenceIndex;
    });
    return it == m_textures.end() ? nullptr : &*it;
}

bool SliceImageLoader::frameReleasedLocked(std::size_t sequenceIndex) const
{
    return m_releasedFrameSequenceIndex && sequenceIndex <= *m_releasedFrameSequenceIndex;
}

bool SliceImageLoader::textureInUseLocked(const FrameTexture &texture) const
{
    // What is shown stays, in case the next frame can not be loaded.
    const bool shown = std::ranges::any_of(m_sources, [&texture](const SourceState &source) {
        return source.currentLayer.textureId == texture.id;
    });
    return shown || (texture.assigned && !frameReleasedLocked(texture.sequenceIndex));
}

// Returns null when the image has to wait for the GPU to finish earlier frames. Only the next few
// frames get a texture, so that there is always one left for the images that are needed first.
SliceImageLoader::FrameTexture* SliceImageLoader::textureForUploadLocked(std::size_t sequenceIndex)
{
    const std::size_t firstFrame = m_releasedFrameSequenceIndex ? *m_releasedFrameSequenceIndex + 1u : 0u;
    if (sequenceIndex >= firstFrame + FramesInTextures) {
        return nullptr;
    }
    const auto it = std::ranges::find_if(m_textures, [this](const FrameTexture &texture) { return !textureInUseLocked(texture); });
    return it == m_textures.end() ? nullptr : &*it;
}

SliceImageLoader::FrameSlot* SliceImageLoader::pendingFrameForSequenceIndex(SourceState &source, std::size_t sourceIndex, std::size_t sequenceIndex) const
{
    FrameSlot *frame = ensureFrameForSequenceIndex(source, sequenceIndex);
    if (!frame || frame->failed || frame->queued || frame->decoding) {
        return nullptr;
    }
    if ((frame->decoded || frame->uploaded) && textureOfFrameLocked(sourceIndex, *frame)) {
        return nullptr;
    }
    if (frameHasPendingSlotLocked(sourceIndex, sequenceIndex)) {
        return nullptr;
    }
    return frame;
}

void SliceImageLoader::releaseFramesUpToSequenceIndexLocked(std::size_t sequenceIndex)
{
    if (m_releasedFrameSequenceIndex && sequenceIndex <= *m_releasedFrameSequenceIndex) {
        return;
    }
    m_releasedFrameSequenceIndex = sequenceIndex;

    for (SourceState &source : m_sources) {
        std::erase_if(source.frames, [this, sequenceIndex](const FrameSlot &frame) {
            return frame.sequenceIndex <= sequenceIndex && frame.frameIndex != m_currentFrameIndex;
        });
    }
}

SliceImageLoader::FrameSlot* SliceImageLoader::frameForSequenceIndex(SourceState &source, std::size_t sequenceIndex)
{
    auto it = std::ranges::find(source.frames, sequenceIndex, &FrameSlot::sequenceIndex);
    return it == source.frames.end() ? nullptr : &*it;
}

const SliceImageLoader::FrameSlot* SliceImageLoader::frameForSequenceIndex(const SourceState &source, std::size_t sequenceIndex) const
{
    auto it = std::ranges::find(source.frames, sequenceIndex, &FrameSlot::sequenceIndex);
    return it == source.frames.end() ? nullptr : &*it;
}

SliceImageLoader::FrameSlot* SliceImageLoader::frameForIndex(SourceState &source, int frameIndex)
{
    auto it = std::ranges::find_if(source.frames, [frameIndex](const FrameSlot &frame) {
        return frame.frameIndex == frameIndex;
    });
    if (it != source.frames.end()) {
        return &*it;
    }
    if (const std::optional<std::size_t> sequenceIndex = sequenceIndexForFrame(source, frameIndex)) {
        return ensureFrameForSequenceIndex(source, *sequenceIndex);
    }
    if (source.frames.size() == 1) {
        return &source.frames.front();
    }
    return nullptr;
}

const SliceImageLoader::FrameSlot* SliceImageLoader::frameForIndex(const SourceState &source, int frameIndex) const
{
    auto it = std::ranges::find_if(source.frames, [frameIndex](const FrameSlot &frame) {
        return frame.frameIndex == frameIndex;
    });
    if (it != source.frames.end()) {
        return &*it;
    }
    if (source.frames.size() == 1) {
        return &source.frames.front();
    }
    return nullptr;
}

const SliceLayer* SliceImageLoader::currentLayerForEye(bool rightEye) const
{
    std::lock_guard lock(m_mutex);
    if (m_sources.empty()) {
        return nullptr;
    }
    if (rightEye && m_sources.size() > 1) {
        return &m_sources[1].currentLayer;
    }
    return &m_sources.front().currentLayer;
}

std::optional<std::size_t> SliceImageLoader::sequenceIndexForFrameLocked(int frameIndex) const
{
    if (m_sources.empty()) {
        return std::nullopt;
    }

    return sequenceIndexForFrame(m_sources.front(), frameIndex);
}

bool SliceImageLoader::frameHasPendingSlotLocked(std::size_t sourceIndex, std::size_t sequenceIndex) const
{
    for (const std::unique_ptr<LoaderSlot> &slot : m_loaderSlots) {
        std::lock_guard slotLock(slot->mutex);
        const bool pending = slot->state == LoaderSlotState::DecodeQueued ||
            slot->state == LoaderSlotState::Decoding ||
            slot->state == LoaderSlotState::Decoded;
        if (pending && slot->buffer.sourceIndex == sourceIndex && slot->buffer.sequenceIndex == sequenceIndex) {
            return true;
        }
    }
    return false;
}

std::optional<std::pair<std::size_t, std::size_t>> SliceImageLoader::nextFrameToScheduleLocked(std::size_t slotIndex)
{
    if (m_sources.empty()) {
        return std::nullopt;
    }

    const std::size_t totalFrames = static_cast<std::size_t>(std::max(0, m_sources.front().totalFrameCount));
    if (totalFrames == 0) {
        return std::nullopt;
    }

    const std::size_t sourceCount = m_sources.size();
    const std::size_t maxLead = std::max<std::size_t>(sourceCount * m_loaderSlots.size() * 2u, sourceCount);
    const std::size_t startSequence = std::min(m_nextScheduleSequenceIndex, totalFrames - 1u);

    for (std::size_t offset = 0; offset < maxLead && startSequence + offset < totalFrames; ++offset) {
        const std::size_t sequenceIndex = startSequence + offset;
        if (m_releasedFrameSequenceIndex && sequenceIndex <= *m_releasedFrameSequenceIndex) {
            continue;
        }
        for (std::size_t sourceOffset = 0; sourceOffset < sourceCount; ++sourceOffset) {
            const std::size_t sourceIndex = (slotIndex + sourceOffset) % sourceCount;
            if (pendingFrameForSequenceIndex(m_sources[sourceIndex], sourceIndex, sequenceIndex)) {
                return std::make_pair(sourceIndex, sequenceIndex);
            }
        }
    }

    return std::nullopt;
}

} // namespace CSlice

