/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef CSLICE_SPLITCAPTUREOUTPUT_H
#define CSLICE_SPLITCAPTUREOUTPUT_H

#include "slicecudatransfer.h"
#include "sliceencoder.h"
#include "sliceyuvconverter.h"
#include "worksignal.h"

#include <sgct/glm.h>
#include <sgct/opengl.h>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <vector>

namespace sgct { class Window; }

namespace CSlice {

class SliceCaptureOutput {
public:
    struct EncoderOptions {
        AVCodecID codec = AV_CODEC_ID_H264;
        std::string hardwareEncoderName;
        int frameRateNum = 1;
        int frameRateDen = 30;
        int inputFrameRateNum = 30;
        int inputFrameRateDen = 1;
        int constantQuality = 23;
        std::string preset = "ultrafast";
        std::string libxTune = "fastdecode";
        std::string nvencTune = "hq";
        bool nvencHardwareFrames = false;
        // The CUDA device that OpenGL runs on, if NVENC should encode straight from its memory.
        AVBufferRef *cudaDevice = nullptr;
        // Let two of the GPU's encoders work on each picture, if it has them (H.265 only).
        bool nvencSplitPictures = false;
        int encodingBitDepth = 8;
        std::string codecProfile;
        std::string tileWidth;
        int maxBitrateMBps = 0;
        std::filesystem::path parameterFile;
        unsigned int maxEncoderThreads = 16;
        bool useOnlyIframes = false;
        int gopSize = 1;
        // Container metadata tags (key, value) written into the file header.
        std::vector<std::pair<std::string, std::string>> containerMetadata;
    };

    struct StillImageOptions {
        AVCodecID codec = AV_CODEC_ID_PNG;
        int quality = 2; // QScale, only used by JPEG
        std::filesystem::path parameterFile;
    };

    SliceCaptureOutput();
    SliceCaptureOutput(const SliceCaptureOutput&) = delete;
    SliceCaptureOutput& operator=(const SliceCaptureOutput&) = delete;
    SliceCaptureOutput(SliceCaptureOutput&&) noexcept = default;
    SliceCaptureOutput& operator=(SliceCaptureOutput&&) noexcept = default;
    ~SliceCaptureOutput();

    // slotFreed is notified when the encoder is done with a frame, so that the next one can be
    // captured. It has to outlive this object.
    void configure(std::filesystem::path output, GLenum pixelFormat, int bytesPerPixel, int captureSlotCount, WorkSignal* slotFreed);
    bool initializeMovie(const sgct::Window& window, const EncoderOptions& options);
    // Writes each frame to an image file of its own. The threads of the global QThreadPool, which
    // all outputs share, compress one image each.
    void initializeStillImages(StillImageOptions options);

    // Starts copying the window's image to a free slot. The frames have to be started in order,
    // sequenceIndex counts them from 0. frameNumber is the number in the name of an image file.
    bool startReadback(sgct::Window& window, int sequenceIndex, int frameNumber);
    // Hands the frames that have arrived from the GPU to the encoder. Never waits, unless block
    // is true: then it waits for all readbacks. Returns false when that or encoding failed.
    bool pump(bool block = false);
    // Ends the movie, or waits for the still images, once all readbacks are handed over. Uses no
    // GL, so that all outputs can do this at the same time, each on a thread of its own.
    bool finish();
    void cleanup();

    bool active() const;
    void setActive(bool active);
    bool hasEncoder() const;
    bool ok() const;
    // Whether NVENC takes the frames from the GPU's memory, without a readback.
    bool usingCudaInterop() const;
    bool usingNvencHardwareFrames() const;
    bool nvencHardwareFramesRequested() const;
    bool readbackQueueFull() const;
    // The number of frames that have arrived from the GPU, which no longer needs their source.
    int readBackFrameCount() const;
    int encodedFrameCount() const;

    const std::filesystem::path& outputPath() const;

private:
    // The way of the frames from the window to the encoder.
    enum class Route {
        Pixels, // read back as they are, for the encoder to convert
        Planes, // converted to the encoder's pixel format on the GPU and then read back
        Cuda // converted on the GPU and encoded there
    };

    struct ReadbackSlot {
        enum class State {
            Free,
            Reading, // the GPU is writing the frame
            Encoding // the encoder is reading the frame; it sets the slot free from its thread
        };

        int index = 0;
        FramePtr cudaFrame;
        GLuint framebuffer = 0;
        GLuint pbo = 0;
        // The memory of the buffer, which stays mapped so that the encoder can read from it.
        const unsigned char* pixels = nullptr;
        std::size_t bytes = 0;
        GLsync fence = nullptr;
        int sequenceIndex = -1;
        int frameNumber = 0;
        glm::ivec2 resolution = glm::ivec2{ 0, 0 };
        std::atomic<State> state = State::Free;
    };

    struct StillImages {
        StillImageOptions options;
        // Set by the threads that compress the images.
        std::atomic_int written = 0;
        std::atomic_bool failed = false;
    };

    bool openEncoder(const EncoderOptions& options, AVBufferRef* cudaDevice);
    void chooseRoute();
    ReadbackSlot* freeReadbackSlot() const;
    std::size_t readbackBytes() const;
    bool ensureReadbackSlotPbo(ReadbackSlot& slot);
    void readBackPixels(ReadbackSlot& slot, GLuint sourceTexture);
    void queueStillImage(const ReadbackSlot& slot, std::function<void()> released);
    SliceCudaTransfer::Progress readbackProgress(const ReadbackSlot& slot) const;
    void destroyReadbackSlot(ReadbackSlot& slot);

    std::filesystem::path m_output;
    // One of them is set, or none when nothing is encoded.
    std::unique_ptr<SliceEncoder> m_encoder;
    std::unique_ptr<StillImages> m_stillImages;
    glm::ivec2 m_resolution = glm::ivec2{ 0, 0 };
    Route m_route = Route::Pixels;
    std::unique_ptr<SliceYuvConverter> m_converter;
    std::unique_ptr<SliceCudaTransfer> m_cudaTransfer;
    // The encoder's thread refers to the slots, so they must not move.
    std::vector<std::unique_ptr<ReadbackSlot>> m_readbackSlots;
    WorkSignal* m_slotFreed = nullptr;
    GLenum m_pixelFormat = GL_RGBA;
    int m_bytesPerPixel = 4;
    int m_captureSlotCount = 4;
    int m_readBackFrames = 0;
    bool m_active = false;
};

} // namespace CSlice

#endif // CSLICE_SLICECAPTUREOUTPUT_H
