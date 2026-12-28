/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef CSLICE_SLICEENCODER_H
#define CSLICE_SLICEENCODER_H

extern "C" {
#ifndef __STDC_CONSTANT_MACROS
#define __STDC_CONSTANT_MACROS
#endif
#include <libavcodec/avcodec.h>
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace CSlice {

struct FreeFrame {
    void operator()(AVFrame *frame) const { av_frame_free(&frame); }
};
using FramePtr = std::unique_ptr<AVFrame, FreeFrame>;

struct ReleaseBuffer {
    void operator()(AVBufferRef *buffer) const { av_buffer_unref(&buffer); }
};
using BufferRef = std::unique_ptr<AVBufferRef, ReleaseBuffer>;

class SliceEncoder {
public:
    SliceEncoder();
    SliceEncoder(const SliceEncoder&) = delete;
    SliceEncoder& operator=(const SliceEncoder&) = delete;
    ~SliceEncoder();

    void setDesiredCodec(AVCodecID codec);
    void setHardwareEncoderName(std::string encoderName);
    void setFrameRate(int numerator, int denominator);
    void setInputFrameRate(int numerator, int denominator);
    void setUseOnlyIframes(bool enabled);
    void setGopSize(int gopSize);
    void setConstantQuality(int constantQuality);
    void setPreset(std::string preset);
    void setLibxTune(std::string tune);
    void setNvencTune(std::string tune);
    void setNvencHardwareFrames(bool enabled);
    // The CUDA device that NVENC takes its frames from. Implies setNvencHardwareFrames().
    void setNvencDevice(AVBufferRef *device);
    // Lets two encoders of the GPU work on each half of a large picture (H.265 only).
    void setNvencSplitPictures(bool enabled);
    void setEncodingBitDepth(int bitDepth);
    // ProRes profile (proxy/lt/standard/hq/4444/4444xq), APV chroma format (422/444) or
    // HAP format (hap/hap_alpha/hap_q). Empty selects the codec's default.
    void setCodecProfile(std::string profile);
    // APV tile width in pixels; the tile height is chosen for the frame. Empty or "auto"
    // chooses the whole tile size.
    void setTileWidth(std::string tileWidth);
    // Software APV (liboapv) only: frames larger than this data rate at the output frame
    // rate are encoded again at a higher QP until they fit. MB is 1,000,000 bytes; 0 is no cap.
    void setMaxBitrateMBps(int megabytesPerSecond);
    void setParameterFile(std::filesystem::path filePath);
    // Container (format-level) metadata tags, written into the file header.
    void setContainerMetadata(std::vector<std::pair<std::string, std::string>> metadata);
    void setInputPixelFormat(AVPixelFormat pixelFormat);

    bool init(const std::filesystem::path &filename, int width, int height, unsigned int maxEncoderThreads);
    // The pixel format of the frames that the encoder is given.
    AVPixelFormat encoderPixelFormat() const;
    // Whether frames can be queued in encoderPixelFormat(). If not, they have to be in the input
    // pixel format.
    bool acceptsConvertedFrames() const;
    // Where to allocate frames that are already in the memory of the hardware encoder, or null.
    AVBufferRef *hardwareFrames() const;
    // Makes a frame of tightly packed pixels without copying them.
    static FramePtr wrapPixels(AVPixelFormat format, int width, int height, const unsigned char *pixels);
    // Queues a frame and returns at once. It is in the input pixel format with the bottom row
    // first, or in the encoder's pixel format or a hardware frame, with the top row first.
    // released is called on the encoder's thread when the frame's memory can be used again.
    // Returns false when an earlier frame could not be encoded; released is then not called.
    bool queueFrame(FramePtr frame, std::function<void()> released);
    // How many of the queued frames the encoder is done with.
    int processedFrameCount() const;
    // Encodes everything that is still queued or held back by the encoder and ends the file.
    // Different encoders can do this at the same time. Returns false when encoding failed.
    bool drain();
    bool isOk() const;
    bool usingNvencHardwareFrames() const;
    bool nvencHardwareFramesRequestedByUser() const;

    // Compresses a picture on the calling thread and writes it to a file. Several threads can do
    // this at the same time. released is called when the pixels are no longer needed, also when
    // it fails. The quality (QScale, 1..31) is only used by JPEG.
    static bool encodeStill(const std::filesystem::path &filename,
        AVCodecID codec,
        int width,
        int height,
        const unsigned char *bgrPixels,
        const std::function<void()> &released,
        int quality,
        const std::filesystem::path &parameterFile = {});

private:
    struct QueuedFrame {
        FramePtr frame;
        std::function<void()> released;
    };

    bool encodeNow(AVFrame *frame, const std::function<void()> &released = {});
    bool drainFilterGraph();
    bool flushFilterGraph();
    bool convertFrame(AVFrame *outFrame, AVFrame *inFrame);
    bool encodeFrame(AVFrame *frame);
    void applyFrameSizeCap(const AVFrame *frame);
    AVCodecContext *frameSizeCapContext(int qp);
    void disableFrameSizeCap(const std::string &reason);
    bool allocateBuffers();
    bool setupCodec(unsigned int maxEncoderThreads, AVDictionary **codecOptions);
    bool setupHardwareFrames(AVHWDeviceType deviceType, AVPixelFormat hardwareFormat, int initialPoolSize, const char *label);
    bool nvencHardwareFramesRequested() const;
    bool vulkanHardwareFramesRequired() const;
    bool setupFilters();
    void applyInputFrameRateFilter();
    void setupOptionsFromJson(AVDictionary **codecOptions);
    void startWorker();
    void stopWorker();
    void workerLoop();
    void cleanup();

    AVFormatContext *m_formatContext = nullptr;
    AVStream *m_stream = nullptr;
    AVCodecContext *m_codecContext = nullptr;
    SwsContext *m_swsContext = nullptr;
    AVFrame *m_filteredFrame = nullptr;
    AVFrame *m_outputFrame = nullptr;
    AVPacket *m_packet = nullptr;
    AVFilterContext *m_bufferSinkContext = nullptr;
    AVFilterContext *m_bufferSourceContext = nullptr;
    AVFilterGraph *m_filterGraph = nullptr;
    AVBufferRef *m_hardwareFilterDeviceContext = nullptr;
    AVHWDeviceType m_hardwareFilterDeviceType = AV_HWDEVICE_TYPE_NONE;
    AVBufferRef *m_encoderHardwareDeviceContext = nullptr;
    AVBufferRef *m_encoderHardwareFramesContext = nullptr;

    AVCodecID m_desiredCodec = AV_CODEC_ID_NONE;
    std::string m_hardwareEncoderName;
    std::filesystem::path m_parameterFile;
    std::vector<std::pair<std::string, std::string>> m_containerMetadata;
    std::string m_filter;
    std::string m_hardwareFilterDeviceId = "0";
    std::string m_preset = "fast";
    std::string m_libxTune = "fastdecode";
    std::string m_nvencTune = "hq";
    std::string m_codecProfile;
    std::string m_tileWidth;
    int m_maxBitrateMBps = 0;
    // Frame size cap state (liboapv): one extra encoder per raised QP, opened on first use.
    std::int64_t m_frameSizeCapBytes = 0;
    bool m_frameSizeCapActive = false;
    int m_frameSizeCapBaseQp = 0;
    AVDictionary *m_frameSizeCapOptions = nullptr;
    std::map<int, AVCodecContext *> m_frameSizeCapContexts;
    AVPacket *m_frameSizeCapPacket = nullptr;
    int m_frameSizeCapFrames = 0;
    int m_frameSizeCapFramesOver = 0;
    int m_frameSizeCapFramesStillOver = 0;
    int m_frameSizeCapHighestQp = 0;
    std::int64_t m_frameSizeCapLargestBase = 0;
    bool m_nvencHardwareFrames = false;
    bool m_nvencSplitPictures = false;
    BufferRef m_nvencDevice;
    bool m_usingNvencHardwareFrames = false;
    // True whenever frames are uploaded into m_encoderHardwareFramesContext
    // before encoding (CUDA for NVENC, Vulkan for apv_vulkan).
    bool m_usingHardwareFrames = false;
    int m_frameCounter = 0;
    int m_width = 0;
    int m_height = 0;
    int m_outputFrameRateNum = 1;
    int m_outputFrameRateDen = 30;
    int m_inputFrameRateNum = 30;
    int m_inputFrameRateDen = 1;
    bool m_controllerUseOnlyIframes = false;
    int m_controllerGopSize = 1;
    int m_constantQuality = -1;
    int m_encodingBitDepth = 8;
    AVPixelFormat m_inputPixelFormat = AV_PIX_FMT_RGBA;
    // Written by the encoder's thread, read by the render thread.
    std::atomic_bool m_ok{false};
    bool m_filterInitialized = false;
    bool m_useDropFrame = false;
    int m_dropFrameCounter = 0;

    std::thread m_workerThread;
    std::mutex m_workerMutex;
    std::condition_variable m_workerStart;
    std::deque<QueuedFrame> m_queue;
    bool m_workerRunning = false;
    std::atomic_int m_processedFrames{0};
    bool m_drained = false;
};

// The APV tile widths in pixels offered besides "auto", smallest first. vulkanEncoder is
// true for apv_vulkan, false for liboapv.
std::vector<int> apvTileWidthOptions(bool vulkanEncoder);

// The "auto" APV tile width for a reference frame (the largest output that uses the codec):
// the smallest of apvTileWidthOptions whose tiles keep that frame within the APV standard's
// 20x20 tiles per frame, so it gets as many tiles as possible without going over. The tile
// height is chosen for the frame as for a chosen width. When no option fits, the widest
// one is used. Returns 0 (the encoder chooses) only for an empty reference size.
int apvAutoTileWidth(int referenceWidth, int referenceHeight, bool vulkanEncoder);

// The APV tile size the encoder uses for a frame. tileWidth is "auto" (or empty) or a tile
// width in pixels; the tile height is chosen for the frame. vulkanEncoder is true for
// apv_vulkan, false for liboapv. auto takes its width from the reference frame size when
// it is given, otherwise from the frame. width and height are 0 when the encoder chooses
// the tiles.
struct ApvTileSize {
    int width = 0;
    int height = 0;
    int columns = 0;
    int rows = 0;
    int requestedWidth = 0;      // the tile width asked for, 0 for auto
    bool automatic = false;      // auto, or an invalid tile width
    bool invalid = false;        // tileWidth was not auto or a multiple of 16 pixels
    bool unconstProfile = false; // liboapv needs an UNCONST profile (outside the APV standard)
};
ApvTileSize apvTileSize(int frameWidth, int frameHeight, const std::string &tileWidth, bool vulkanEncoder,
    int referenceWidth = 0, int referenceHeight = 0);

// AV_CODEC_ID_NONE when C-Slice has no codec with this name.
AVCodecID codecIdFromName(std::string codecName);
bool isMovieCodec(AVCodecID codec);
std::filesystem::path numberedOutputPath(const std::filesystem::path &output, int frameIndex);

} // namespace CSlice

#endif // CSLICE_SLICEENCODER_H
