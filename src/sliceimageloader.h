/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef CSLICE_SPLITIMAGELOADER_H
#define CSLICE_SPLITIMAGELOADER_H

#include "slicemedialoader.h"

#include "slicewuffs.h"

#include <sgct/opengl.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <QString>

namespace CSlice {

class SliceImageLoader : public SliceMediaLoader {
public:
    using SourceOptions = SliceSourceOptions;
    using VerificationError = SliceVerificationError;
    using VerificationResult = SliceVerificationResult;
    using VerificationProgressCallback = SliceVerificationProgressCallback;
    using RenderOptions = SliceRenderOptions;

    SliceImageLoader() = default;
    SliceImageLoader(const SliceImageLoader&) = delete;
    SliceImageLoader& operator=(const SliceImageLoader&) = delete;
    ~SliceImageLoader() override;

    void configureBudgets(int loadingThreadCount) override;
    bool setWorkSignal(WorkSignal *signal) override;

    bool addSource(const SourceOptions &sourceOptions,
                   const RenderOptions &renderOptions,
                   std::string *errorMessage = nullptr) override;

    void startLoading() override;
    void setPaused(bool paused) override;
    void resetLoadingFromFrame(int frameIndex) override;
    void initializeGL() override;
    void update(bool updateRendering = true) override;
    void uploadPendingTextures(int frameIndex, bool forceCurrentFrame = false) override;
    void advanceFrames() override;
    bool showFrame(int frameIndex, bool allowFailedFrames = false) override;
    void releaseFrame(int frameIndex) override;
    void cleanup() override;

    bool empty() const override;
    bool ready() const override;
    int layerCount() const override;
    const SliceLayer* layer(int index) const override;
    const SliceLayer* layerForEye(bool rightEye) const override;
    int currentFrameIndex(bool rightEye = false) const override;
    int loadedFrameCount() const override;
    int totalFrameCount() const override;
    int effectiveLoadingThreadCount() const override;
    std::optional<VerificationError> takeFirstFailure() override;
    std::vector<std::string> takeLogMessages() override;
    std::string takeThroughputReport() override;
    std::vector<std::string> stallDiagnostics() const override;
    std::vector<std::string> cancelHungReads(double timeoutSeconds) override;

    // A read blocked longer than this is cancelled (Windows: CancelSynchronousIo) and retried.
    // Overridable in the node with the CSLICE_READ_TIMEOUT_SECONDS environment variable.
    // While the source's share or drive is unreachable, failed reads are retried until it is
    // back; otherwise a frame fails after MaxReadAttempts reads.
    static constexpr double DefaultReadTimeoutSeconds = 60.0;
    static constexpr int MaxReadAttempts = 3;

    // A single file read or decode slower than this is logged as SlowRead/SlowDecode.
    // Heavy (~70 MB) frames over a ~250 MB/s share take 3-8 s per read with 16 loaders in
    // parallel, so the threshold sits above that to flag only real outliers / hangs.
    static constexpr double SlowOperationMs = 10000.0;

    // Decodes all images of a source on threadCount threads.
    static VerificationResult verifySource(const SourceOptions &sourceOptions,
        int threadCount,
        VerificationProgressCallback progressCallback = nullptr,
        void *progressUserData = nullptr,
        int sizeWarningPercent = 0);

private:
    struct FrameSlot {
        int frameIndex = 0;
        std::size_t sequenceIndex = 0;
        std::filesystem::path path;
        unsigned int textureId = 0;
        bool queued = false;
        bool decoding = false;
        bool decoded = false;
        bool uploaded = false;
        bool loadedOnce = false;
        bool failed = false;
        std::string error;
    };

    // A texture that images are uploaded to. The loader slots share a few of them, since the
    // textures take up far more of the graphics memory than anything else.
    struct FrameTexture {
        unsigned int id = 0;
        int width = 0;
        int height = 0;
        Wuffs::Image::PixelDataFormat format = Wuffs::Image::PixelDataFormat::Rgb8;
        // The image in it.
        bool assigned = false;
        std::size_t sourceIndex = 0;
        std::size_t sequenceIndex = 0;
        int frameIndex = 0;
    };

    // How many frames can have their images in textures: one that the GPU still reads back, one
    // that is drawn and one that is uploaded.
    static constexpr std::size_t FramesInTextures = 3;

    // The image a loader slot works on.
    struct DecodeBuffer {
        Wuffs::Image image;
        std::filesystem::path path;
        std::size_t sourceIndex = 0;
        std::size_t sequenceIndex = 0;
        int frameIndex = 0;
    };

    enum class LoaderSlotState {
        Idle,
        DecodeQueued,
        Decoding,
        Decoded,
        Uploading, // the GPU is reading the upload buffer
        Stopping
    };

    struct LoaderSlot {
        mutable std::mutex mutex;
        std::condition_variable workAvailable;
        std::thread worker;
        Wuffs::DecodeContext decodeContext;
        DecodeBuffer buffer;
        // The upload buffer stays mapped, so that the worker decodes straight into it.
        unsigned int pbo = 0;
        unsigned char *pboMemory = nullptr;
        std::size_t pboBytes = 0;
        GLsync uploadFence = nullptr; // signalled when the GPU has read the upload buffer
        LoaderSlotState state = LoaderSlotState::Idle;
        bool stopping = false;
        // Diagnostics: when the slot entered its current state, and its decode count.
        std::chrono::steady_clock::time_point stateSince = std::chrono::steady_clock::now();
        std::size_t completedDecodes = 0;
        // Hung-read handling: set when the watchdog cancelled this worker's blocked I/O.
        bool ioCancelled = false;
        std::chrono::steady_clock::time_point lastCancelAt{};
        // Set when workerLoop() returns, so stopWorkers() knows when to stop cancelling I/O.
        std::atomic<bool> exited = false;
    };

    // Accumulated by worker threads, reported and reset by takeThroughputReport().
    struct ThroughputStats {
        std::chrono::steady_clock::time_point since = std::chrono::steady_clock::now();
        int decodedImages = 0;
        int failedImages = 0;
        std::uint64_t bytes = 0;
        double readMs = 0.0;
        double decodeMs = 0.0;
        double maxReadMs = 0.0;
        double maxDecodeMs = 0.0;
        std::filesystem::path slowestReadPath;
    };

    struct SourceState {
        std::string identifier;
        RenderOptions renderOptions;
        SliceLayer currentLayer;
        std::deque<FrameSlot> frames;
        std::filesystem::path input;
        QString directory;
        QString prefix;
        QString suffix;
        int start = 0;
        int stop = 0;
        int step = 1;
        int direction = 1;
        int digitCount = 0;
        int totalFrameCount = 0;
        int loadedFrameCount = 0;
        bool sequence = false;
        std::map<int, std::filesystem::path> resolvedFramePaths;
    };

    static void applyRenderOptions(SliceLayer &layer, const RenderOptions &options);
    static std::deque<FrameSlot> buildFrameList(const SourceOptions &sourceOptions, std::string *errorMessage);
    static bool configureSourceState(SourceState &source, const SourceOptions &sourceOptions, std::string *errorMessage);
    static int frameIndexAt(const SourceState &source, std::size_t sequenceIndex);
    static FrameSlot buildFrameSlot(const SourceState &source, std::size_t sequenceIndex);
    static FrameSlot* ensureFrameForSequenceIndex(SourceState &source, std::size_t sequenceIndex);
    static std::optional<std::size_t> sequenceIndexForFrame(const SourceState &source, int frameIndex);

    void startWorkers();
    void stopWorkers();
    void scheduleFrames();
    void scheduleFramesLocked();
    void workerLoop(std::size_t workerIndex);
    void ensureGlResources();
    void uploadDecodedSlots(int frameIndex);
    void uploadBufferToTexture(LoaderSlot &slot, FrameTexture &texture);
    static bool ensureUploadBuffer(LoaderSlot &slot, std::size_t bytes);
    void clearFrameStateLocked(FrameSlot &frame);
    const FrameTexture* textureOfFrameLocked(std::size_t sourceIndex, const FrameSlot &frame) const;
    bool frameReleasedLocked(std::size_t sequenceIndex) const;
    bool textureInUseLocked(const FrameTexture &texture) const;
    FrameTexture* textureForUploadLocked(std::size_t sequenceIndex);
    void releaseFramesUpToSequenceIndexLocked(std::size_t sequenceIndex);
    FrameSlot* pendingFrameForSequenceIndex(SourceState &source, std::size_t sourceIndex, std::size_t sequenceIndex) const;
    FrameSlot* frameForSequenceIndex(SourceState &source, std::size_t sequenceIndex);
    const FrameSlot* frameForSequenceIndex(const SourceState &source, std::size_t sequenceIndex) const;
    FrameSlot* frameForIndex(SourceState &source, int frameIndex);
    const FrameSlot* frameForIndex(const SourceState &source, int frameIndex) const;
    const SliceLayer* currentLayerForEye(bool rightEye) const;
    std::optional<std::size_t> sequenceIndexForFrameLocked(int frameIndex) const;
    bool frameHasPendingSlotLocked(std::size_t sourceIndex, std::size_t sequenceIndex) const;
    std::optional<std::pair<std::size_t, std::size_t>> nextFrameToScheduleLocked(std::size_t slotIndex);

    std::vector<SourceState> m_sources;
    std::vector<std::unique_ptr<LoaderSlot>> m_loaderSlots;
    std::vector<FrameTexture> m_textures;
    mutable std::mutex m_mutex;
    WorkSignal *m_workSignal = nullptr;
    std::deque<VerificationError> m_failures;
    bool m_stopping = false;
    bool m_paused = false;
    int m_loadingThreadCount = 1;
    int m_effectiveLoadingThreadCount = 1;
    int m_currentFrameIndex = 0;
    std::size_t m_currentFrameSequenceIndex = 0;
    std::optional<std::size_t> m_releasedFrameSequenceIndex;
    std::size_t m_nextScheduleSequenceIndex = 0;

    mutable std::mutex m_diagnosticsMutex;
    ThroughputStats m_throughput;
    std::deque<std::string> m_logMessages;
};

} // namespace CSlice

#endif // CSLICE_SLICEIMAGELOADER_H
