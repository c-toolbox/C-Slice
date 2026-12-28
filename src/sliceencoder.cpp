/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "sliceencoder.h"

#include "utils/pathstrings.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <iomanip>
#include <sstream>

#ifdef _MSC_VER
#include <malloc.h>
#undef av_err2str
#define av_err2str(errnum) av_make_error_string(reinterpret_cast<char*>(_alloca(AV_ERROR_MAX_STRING_SIZE)), AV_ERROR_MAX_STRING_SIZE, errnum)
#endif

// AV_CODEC_ID_APV is an enum constant rather than a preprocessor macro, so it
// cannot be probed with #ifdef. APV was introduced in libavcodec 62.
#if LIBAVCODEC_VERSION_MAJOR >= 62
#define CSLICE_HAS_APV 1
#else
#define CSLICE_HAS_APV 0
#endif

namespace {

std::string toLower(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return value;
}

std::string normalizedCodecName(std::string value)
{
    value = toLower(std::move(value));
    std::replace(value.begin(), value.end(), '_', ' ');
    std::replace(value.begin(), value.end(), '-', ' ');
    return value;
}

std::string toString(int value)
{
    return std::to_string(value);
}

const char *codecName(const AVCodec *codec)
{
    return codec && codec->long_name ? codec->long_name : "unknown";
}

void setCodecOption(AVDictionary **options, const char *name, const std::string &value)
{
    if (options && name && !value.empty()) {
        av_dict_set(options, name, value.c_str(), 0);
    }
}

void setCodecOption(AVDictionary **options, const char *name, const char *value)
{
    if (options && name && value && value[0] != '\0') {
        av_dict_set(options, name, value, 0);
    }
}

std::string nvencPresetName(std::string preset)
{
    preset = toLower(std::move(preset));
    for (char character : preset) {
        if (character >= '1' && character <= '7') {
            return std::string("p") + character;
        }
    }
    return "p4";
}

std::string libxTuneName(std::string tune)
{
    tune = normalizedCodecName(std::move(tune));
    if (tune == "none" || tune == "default") return {};
    if (tune == "film") return "film";
    if (tune == "animation") return "animation";
    if (tune == "grain") return "grain";
    if (tune == "still image" || tune == "stillimage") return "stillimage";
    if (tune == "psnr") return "psnr";
    if (tune == "ssim") return "ssim";
    if (tune == "fast decode" || tune == "fastdecode") return "fastdecode";
    if (tune == "zero latency" || tune == "zerolatency") return "zerolatency";
    return tune;
}

std::string nvencTuneName(std::string tune)
{
    tune = normalizedCodecName(std::move(tune));
    if (tune == "none" || tune == "default") return {};
    if (tune == "high quality" || tune == "hq") return "hq";
    if (tune == "low latency" || tune == "ll") return "ll";
    if (tune == "ultra low latency" || tune == "ull") return "ull";
    if (tune == "lossless") return "lossless";
    return tune;
}

// Maps the shared libx-style preset names onto the speed presets understood by
// the liboapv software encoder (fastest/fast/medium/slow/placebo).
std::string apvPresetName(std::string preset)
{
    preset = normalizedCodecName(std::move(preset));
    if (preset == "ultrafast" || preset == "superfast" || preset == "fastest") return "fastest";
    if (preset == "veryfast" || preset == "faster" || preset == "fast") return "fast";
    if (preset == "slow" || preset == "slower") return "slow";
    if (preset == "veryslow" || preset == "placebo") return "placebo";
    return "medium";
}

// APV tile limits. The standard allows tiles of at least 256x128 pixels and at most
// 20x20 tiles per frame. The patched FFmpeg (eriksunden/FFmpeg, release/9.1) decodes up
// to 64x64 tiles, and its liboapv wrapper accepts liboapv's UNCONST profiles
// (422-10-UNCONST, ...), which lift the tile limits for the software encoder.
constexpr int apvMbSize = 16;
constexpr int apvMinTileWidth = 256;
constexpr int apvMinTileHeight = 128;
constexpr int apvMaxTileGrid = 20;
constexpr int apvMaxTileGridExtended = 64;

// The frame size cap raises the liboapv QP in these steps; 3 makes heavy frames about
// 15-20% smaller per step.
constexpr int apvMaxQp = 63;
constexpr int apvFrameSizeCapQpStep = 3;

double megabytes(std::int64_t bytes)
{
    return static_cast<double>(bytes) / 1e6;
}

int apvTileCount(int frameSize, int tileSize)
{
    return (frameSize + tileSize - 1) / tileSize;
}

// True when tiles of this size are outside the APV standard limits for the frame.
bool apvTileSizeIsNonStandard(int width, int height, int tileWidth, int tileHeight)
{
    return tileWidth < apvMinTileWidth || tileHeight < apvMinTileHeight
        || apvTileCount(width, tileWidth) > apvMaxTileGrid || apvTileCount(height, tileHeight) > apvMaxTileGrid;
}

// True when FFmpeg's liboapv wrapper accepts the UNCONST profiles (the patched FFmpeg);
// an unpatched FFmpeg rejects them. Checked once by opening a small encoder.
bool liboapvSupportsUnconst()
{
    static const bool supported = [] {
        const AVCodec *codec = avcodec_find_encoder_by_name("liboapv");
        if (!codec) {
            return false;
        }
        AVCodecContext *context = avcodec_alloc_context3(codec);
        if (!context) {
            return false;
        }
        context->width = apvMinTileWidth;
        context->height = apvMinTileHeight;
        context->pix_fmt = AV_PIX_FMT_YUV422P10LE;
        context->time_base = { 1, 25 };
        context->framerate = { 25, 1 };
        AVDictionary *options = nullptr;
        av_dict_set(&options, "oapv-params", "profile=422-10-UNCONST:tile-w=64:tile-h=64", 0);
        const bool opened = avcodec_open2(context, codec, &options) >= 0;
        av_dict_free(&options);
        avcodec_free_context(&context);
        std::fprintf(stderr, "liboapv UNCONST profiles: %s\n", opened ? "supported" : "not supported (unpatched FFmpeg)");
        return opened;
    }();
    return supported;
}

// The APV tile size in pixels for a chosen tile width. The width is kept within the
// encoder's limits for the frame. The height divides the frame height into rows of equal
// height and is the one closest to the width, so tiles are close to square and there is no
// short last row; of two equally close heights the lower one is used (more rows decode
// faster). When no such height is within 1.5 times the width, the tiles are square and the
// last row is shorter. The tiles per frame are at most 64x64 for apv_vulkan and for liboapv
// with an UNCONST profile, otherwise 20x20; liboapv without an UNCONST profile also keeps
// to the 256x128 minimum. apv_vulkan takes at most 32x16 and 256 macroblocks per tile.
// maxGrid, when above 0, lowers the tiles per frame to at most maxGrid x maxGrid.
// Returns {0, 0} (the encoder chooses) when no tile fits apv_vulkan's limits.
std::pair<int, int> apvTileSizeForWidth(int width, int height, int tileWidth, bool vulkan, bool unconst, int maxGrid = 0)
{
    const bool standard = !vulkan && !unconst;
    int grid = standard ? apvMaxTileGrid : apvMaxTileGridExtended;
    if (maxGrid > 0) {
        grid = std::min(grid, maxGrid);
    }
    const int frameMbsX = apvTileCount(width, apvMbSize);
    const int frameMbsY = apvTileCount(height, apvMbSize);

    int tileMbsX = std::max(tileWidth / apvMbSize, apvTileCount(frameMbsX, grid));
    if (standard) {
        tileMbsX = std::max(tileMbsX, apvMinTileWidth / apvMbSize);
    }
    if (vulkan) {
        tileMbsX = std::min(tileMbsX, 32);
        if (apvTileCount(frameMbsX, tileMbsX) > grid) {
            return { 0, 0 };
        }
    }
    tileMbsX = std::min(tileMbsX, frameMbsX);

    int minMbsY = std::max(1, apvTileCount(frameMbsY, grid));
    if (standard) {
        minMbsY = std::max(minMbsY, apvMinTileHeight / apvMbSize);
    }
    minMbsY = std::min(minMbsY, frameMbsY);
    int maxMbsY = frameMbsY;
    if (vulkan) {
        maxMbsY = std::min({ maxMbsY, 16, 256 / tileMbsX });
    }
    if (minMbsY > maxMbsY) {
        return { 0, 0 };
    }

    const int target = std::clamp(tileMbsX, minMbsY, maxMbsY);
    int tileMbsY = 0;
    for (int candidate = minMbsY; candidate <= maxMbsY; ++candidate) {
        if (frameMbsY % candidate == 0 && (tileMbsY == 0 || std::abs(candidate - target) < std::abs(tileMbsY - target))) {
            tileMbsY = candidate;
        }
    }
    if (tileMbsY == 0 || 2 * tileMbsY > 3 * target || 3 * tileMbsY < 2 * target) {
        tileMbsY = target;
    }
    return { tileMbsX * apvMbSize, tileMbsY * apvMbSize };
}

// Valid quality range (CRF, CQ, QScale or QP) of the opened encoder. Matches
// CSlice::qualityRangeForCodec, which the UI and encoding configs use.
std::pair<int, int> qualityRangeForEncoder(AVCodecID codecId, const std::string &encoderName)
{
    if (encoderName == "apv_vulkan") return { 0, 255 };
#if CSLICE_HAS_APV
    if (codecId == AV_CODEC_ID_APV) return { 0, 63 };
#endif
    // prores_ks: 0 sizes frames from the profile, 1..64 is a fixed quantiser.
    if (codecId == AV_CODEC_ID_PRORES) return { 0, 64 };
    if (codecId == AV_CODEC_ID_VP8 || codecId == AV_CODEC_ID_VP9) return { 0, 63 };
    if (codecId == AV_CODEC_ID_MPEG1VIDEO || codecId == AV_CODEC_ID_MPEG2VIDEO || codecId == AV_CODEC_ID_MPEG4
        || codecId == AV_CODEC_ID_MJPEG) {
        return { 1, 31 };
    }
    return { 0, 51 };
}

// prores_ks profile name, defaulting to HQ.
std::string proresProfileName(std::string profile)
{
    profile = toLower(std::move(profile));
    if (profile == "proxy" || profile == "lt" || profile == "standard" || profile == "hq" || profile == "4444" || profile == "4444xq") {
        return profile;
    }
    return "hq";
}

bool codecSupports10Bit(AVCodecID codecId)
{
    return codecId == AV_CODEC_ID_H264 || codecId == AV_CODEC_ID_HEVC || codecId == AV_CODEC_ID_PRORES || codecId == AV_CODEC_ID_FFV1;
}

} // namespace

namespace CSlice {

SliceEncoder::SliceEncoder() = default;

SliceEncoder::~SliceEncoder()
{
    cleanup();
}

void SliceEncoder::setDesiredCodec(AVCodecID codec)
{
    m_desiredCodec = codec;
}

void SliceEncoder::setHardwareEncoderName(std::string encoderName)
{
    m_hardwareEncoderName = std::move(encoderName);
}

void SliceEncoder::setFrameRate(int numerator, int denominator)
{
    m_outputFrameRateNum = std::max(1, numerator);
    m_outputFrameRateDen = std::max(1, denominator);
}

void SliceEncoder::setInputFrameRate(int numerator, int denominator)
{
    m_inputFrameRateNum = std::max(1, numerator);
    m_inputFrameRateDen = std::max(1, denominator);
}

void SliceEncoder::setUseOnlyIframes(bool enabled)
{
    m_controllerUseOnlyIframes = enabled;
}

void SliceEncoder::setGopSize(int gopSize)
{
    m_controllerGopSize = std::clamp(gopSize, 1, 60);
}

void SliceEncoder::setConstantQuality(int constantQuality)
{
    // The range depends on the codec; it is clamped in setupCodec once the encoder is known.
    if (constantQuality >= 0) {
        m_constantQuality = constantQuality;
    }
}

void SliceEncoder::setPreset(std::string preset)
{
    m_preset = std::move(preset);
}

void SliceEncoder::setLibxTune(std::string tune)
{
    m_libxTune = std::move(tune);
}

void SliceEncoder::setNvencTune(std::string tune)
{
    m_nvencTune = std::move(tune);
}

void SliceEncoder::setNvencHardwareFrames(bool enabled)
{
    m_nvencHardwareFrames = enabled;
}

void SliceEncoder::setNvencDevice(AVBufferRef *device)
{
    m_nvencDevice.reset(device ? av_buffer_ref(device) : nullptr);
}

void SliceEncoder::setNvencSplitPictures(bool enabled)
{
    m_nvencSplitPictures = enabled;
}

void SliceEncoder::setEncodingBitDepth(int bitDepth)
{
    // 12-bit is used by APV only; the other codecs treat it as 10-bit.
    m_encodingBitDepth = bitDepth >= 12 ? 12 : (bitDepth >= 10 ? 10 : 8);
}

void SliceEncoder::setCodecProfile(std::string profile)
{
    m_codecProfile = std::move(profile);
}

void SliceEncoder::setTileWidth(std::string tileSize)
{
    m_tileWidth = std::move(tileSize);
}

void SliceEncoder::setMaxBitrateMBps(int megabytesPerSecond)
{
    m_maxBitrateMBps = std::max(0, megabytesPerSecond);
}

void SliceEncoder::setParameterFile(std::filesystem::path filePath)
{
    m_parameterFile = std::move(filePath);
}

void SliceEncoder::setContainerMetadata(std::vector<std::pair<std::string, std::string>> metadata)
{
    m_containerMetadata = std::move(metadata);
}

void SliceEncoder::setInputPixelFormat(AVPixelFormat pixelFormat)
{
    m_inputPixelFormat = pixelFormat;
}

bool SliceEncoder::init(const std::filesystem::path &filename, int width, int height, unsigned int maxEncoderThreads)
{
    cleanup();
    m_width = width;
    m_height = height;
    m_frameCounter = 0;

    // FFmpeg expects UTF-8 file names on every platform.
    const std::string filenameString = pathToUtf8(filename);
    std::error_code removeError;
    if (std::filesystem::exists(filename, removeError)) {
        std::filesystem::remove(filename, removeError);
        if (removeError || std::filesystem::exists(filename, removeError)) {
            std::fprintf(stderr, "Failed to remove existing output file '%s': %s\n", filenameString.c_str(), removeError.message().c_str());
            return false;
        }
    }

    int ret = avformat_alloc_output_context2(&m_formatContext, nullptr, nullptr, filenameString.c_str());
    if (ret < 0 || !m_formatContext) {
        std::fprintf(stderr, "Failed to allocate output context for '%s': %s\n", filenameString.c_str(), av_err2str(ret));
        return false;
    }

    const AVCodec *codec = nullptr;
    if (!m_hardwareEncoderName.empty()) {
        codec = avcodec_find_encoder_by_name(m_hardwareEncoderName.c_str());
    }
    else if (m_desiredCodec == AV_CODEC_ID_NONE) {
        codec = avcodec_find_encoder(m_formatContext->oformat->video_codec);
    }
    else if (m_desiredCodec == AV_CODEC_ID_VP8) {
        codec = avcodec_find_encoder_by_name("libvpx");
    }
    else if (m_desiredCodec == AV_CODEC_ID_VP9) {
        codec = avcodec_find_encoder_by_name("libvpx-vp9");
    }
    else if (m_desiredCodec == AV_CODEC_ID_PRORES) {
        codec = avcodec_find_encoder_by_name("prores_ks");
    }
    else if (m_desiredCodec == AV_CODEC_ID_H264) {
        // Force libx264; otherwise newer FFmpeg builds may pick a hardware encoder
        // (h264_nvenc/h264_qsv/h264_amf) for which the libx264-specific private
        // options applied below (crf/preset/profile/tune) are invalid and crash
        // inside avcodec_open2.
        codec = avcodec_find_encoder_by_name("libx264");
        if (!codec) {
            codec = avcodec_find_encoder(AV_CODEC_ID_H264);
        }
    }
    else if (m_desiredCodec == AV_CODEC_ID_HEVC) {
        codec = avcodec_find_encoder_by_name("libx265");
        if (!codec) {
            codec = avcodec_find_encoder(AV_CODEC_ID_HEVC);
        }
    }
    else if (m_desiredCodec == AV_CODEC_ID_FFV1) {
        codec = avcodec_find_encoder(AV_CODEC_ID_FFV1);
    }
    else {
        codec = avcodec_find_encoder(m_desiredCodec);
    }

    if (!codec) {
        std::fprintf(stderr, "Requested FFmpeg encoder was not found for '%s'\n", filenameString.c_str());
        return false;
    }

    // Follow FFmpeg 5.1 muxing.c example: create the stream first with NULL codec,
    // assign its id, then allocate the encoder context separately. Avoids
    // codec-defaults being applied twice through both avformat_new_stream and
    // avcodec_alloc_context3 (which can leave inconsistent fields and trip the
    // libx264 wrapper inside avcodec_open2).
    m_stream = avformat_new_stream(m_formatContext, nullptr);
    if (!m_stream) {
        std::fprintf(stderr, "Failed to create output video stream\n");
        return false;
    }
    m_stream->id = static_cast<int>(m_formatContext->nb_streams - 1);

    m_codecContext = avcodec_alloc_context3(codec);
    if (!m_codecContext) {
        std::fprintf(stderr, "Failed to allocate codec context for '%s'\n", codecName(codec));
        return false;
    }
    m_codecContext->codec_id = codec->id;
    m_codecContext->codec_type = AVMEDIA_TYPE_VIDEO;

    AVDictionary *codecOptions = nullptr;
    if (!setupCodec(maxEncoderThreads, &codecOptions)) {
        av_dict_free(&codecOptions);
        return false;
    }

    if (nvencHardwareFramesRequested()) {
        if (setupHardwareFrames(AV_HWDEVICE_TYPE_CUDA, AV_PIX_FMT_CUDA, 8, "NVENC")) {
            m_usingNvencHardwareFrames = true;
        }
        else {
            std::fprintf(stderr, "Falling back to software-frame NVENC input.\n");
        }
    }
    else if (vulkanHardwareFramesRequired()) {
        // Vulkan encoders only accept Vulkan frames; there is no software-input fallback.
        if (!setupHardwareFrames(AV_HWDEVICE_TYPE_VULKAN, AV_PIX_FMT_VULKAN, 0, "Vulkan")) {
            av_dict_free(&codecOptions);
            return false;
        }
    }

    if (m_frameSizeCapActive) {
        // avcodec_open2 removes the options it uses; the cap encoders are opened with the same ones.
        av_dict_copy(&m_frameSizeCapOptions, codecOptions, 0);
        // A parameter file may have replaced the QP.
        if (const AVDictionaryEntry *qp = av_dict_get(codecOptions, "qp", nullptr, 0)) {
            m_frameSizeCapBaseQp = m_frameSizeCapHighestQp = std::clamp(std::atoi(qp->value), 0, apvMaxQp);
            m_frameSizeCapActive = m_frameSizeCapBaseQp < apvMaxQp;
        }
    }

    ret = avcodec_open2(m_codecContext, codec, &codecOptions);
    if (ret < 0) {
        av_dict_free(&codecOptions);
        std::fprintf(stderr, "Failed to open codec '%s': %s\n", codecName(codec), av_err2str(ret));
        return false;
    }
    av_dict_free(&codecOptions);

    const AVPixelFormat conversionPixelFormat = encoderPixelFormat();

    // Allocate SwsContext manually using the modern FFmpeg API.
    // This allows explicit control over the thread count for multi-threaded scaling.
    m_swsContext = static_cast<SwsContext*>(sws_alloc_context());
    if (!m_swsContext) {
        std::fprintf(stderr, "Could not allocate SwsContext\n");
        return false;
    }

    // Set scaling parameters via av_opt_set
    av_opt_set_int(m_swsContext, "srcw", m_width, 0);
    av_opt_set_int(m_swsContext, "srch", m_height, 0);
    av_opt_set_int(m_swsContext, "dstw", m_width, 0);
    av_opt_set_int(m_swsContext, "dsth", m_height, 0);
    av_opt_set_int(m_swsContext, "src_format", m_inputPixelFormat, 0);
    av_opt_set_int(m_swsContext, "dst_format", conversionPixelFormat, 0);
    av_opt_set_int(m_swsContext, "flags", SWS_FAST_BILINEAR, 0);

    // Set explicit thread count for multi-threaded scaling/color conversion
    unsigned int swsThreads = std::max(2u, std::thread::hardware_concurrency());
    swsThreads = std::min(swsThreads, std::max(1u, maxEncoderThreads));
    if (m_codecContext->codec_id == AV_CODEC_ID_HEVC) {
        swsThreads = std::min(swsThreads, 16u);
    }
    av_opt_set_int(m_swsContext, "threads", static_cast<int>(swsThreads), 0);

    // Initialize the context
    ret = sws_init_context(m_swsContext, nullptr, nullptr);
    if (ret < 0) {
        std::fprintf(stderr, "Could not initialize SwsContext: %s\n", av_err2str(ret));
        sws_freeContext(m_swsContext);
        m_swsContext = nullptr;
        return false;
    }

    applyInputFrameRateFilter();

    if (!setupFilters()) {
        return false;
    }

    ret = avcodec_parameters_from_context(m_stream->codecpar, m_codecContext);
    if (ret < 0) {
        std::fprintf(stderr, "Could not copy codec parameters: %s\n", av_err2str(ret));
        return false;
    }
    if (std::strcmp(m_formatContext->oformat->name, "mpeg") == 0) {
        // .mpg files are written for a decoder that buffers 230 KB unless the stream says otherwise.
        // Large pictures do not fit, and FFmpeg logs errors for each of them. This is the most it allows.
        constexpr std::int64_t decoderBufferBits = (8191 - 6) * 1024 * 8;
        if (const AVPacketSideData *sideData = av_packet_side_data_get(m_stream->codecpar->coded_side_data,
                m_stream->codecpar->nb_coded_side_data, AV_PKT_DATA_CPB_PROPERTIES)) {
            reinterpret_cast<AVCPBProperties *>(sideData->data)->buffer_size = decoderBufferBits;
        }
    }

    if (!(m_formatContext->oformat->flags & AVFMT_NOFILE)) {
        ret = avio_open(&m_formatContext->pb, filenameString.c_str(), AVIO_FLAG_WRITE);
        if (ret < 0) {
            std::fprintf(stderr, "Could not open '%s': %s\n", filenameString.c_str(), av_err2str(ret));
            return false;
        }
    }

    for (const auto &[key, value] : m_containerMetadata) {
        std::fprintf(stderr, "Metadata %s=%s\n", key.c_str(), value.c_str());
        av_dict_set(&m_formatContext->metadata, key.c_str(), value.c_str(), 0);
    }

    AVDictionary *opts = nullptr;
    av_dict_set(&opts, "write_tmcd", "1", 0);
    av_dict_set(&opts, "update", "1", 0); // a still image is one file without a number pattern
    ret = avformat_write_header(m_formatContext, &opts);
    av_dict_free(&opts);
    if (ret < 0) {
        std::fprintf(stderr, "Error opening output file '%s': %s\n", filenameString.c_str(), av_err2str(ret));
        return false;
    }

    if (!allocateBuffers()) {
        return false;
    }

    m_ok = true;
    startWorker();
    return true;
}

AVPixelFormat SliceEncoder::encoderPixelFormat() const
{
    return m_usingHardwareFrames && m_encoderHardwareFramesContext
        ? reinterpret_cast<const AVHWFramesContext *>(m_encoderHardwareFramesContext->data)->sw_format
        : m_codecContext->pix_fmt;
}

bool SliceEncoder::acceptsConvertedFrames() const
{
    // These encoders make their own copy of a frame. Others keep frames until later, so that
    // their memory can not be used again when the encoder has returned.
    static constexpr std::array<std::string_view, 4> copyingEncoders = { "libx264", "libx265", "h264_nvenc", "hevc_nvenc" };
    return !m_filterInitialized && std::ranges::contains(copyingEncoders, std::string_view(m_codecContext->codec->name));
}

AVBufferRef *SliceEncoder::hardwareFrames() const
{
    return m_encoderHardwareFramesContext;
}

FramePtr SliceEncoder::wrapPixels(AVPixelFormat format, int width, int height, const unsigned char *pixels)
{
    FramePtr frame(av_frame_alloc());
    if (!frame) {
        return nullptr;
    }
    frame->format = format;
    frame->width = width;
    frame->height = height;
    const int bytes = av_image_fill_arrays(frame->data, frame->linesize, pixels, format, width, height, 1);
    if (bytes < 0) {
        return nullptr;
    }
    // FFmpeg copies the pixels of frames that have no buffer reference, which takes longer than
    // to convert them. This reference does not own the pixels.
    frame->buf[0] = av_buffer_create(const_cast<std::uint8_t *>(pixels), static_cast<size_t>(bytes),
        [](void *, std::uint8_t *) {}, nullptr, AV_BUFFER_FLAG_READONLY);
    return frame->buf[0] ? std::move(frame) : nullptr;
}

bool SliceEncoder::queueFrame(FramePtr frame, std::function<void()> released)
{
    if (!frame || !m_ok) {
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(m_workerMutex);
        m_queue.push_back(QueuedFrame{ std::move(frame), std::move(released) });
    }
    m_workerStart.notify_one();
    return true;
}

int SliceEncoder::processedFrameCount() const
{
    return m_processedFrames.load();
}

bool SliceEncoder::encodeNow(AVFrame *frame, const std::function<void()> &released)
{
    // The frame's memory is given back as soon as it is converted, so that the next frame can be
    // read into it while this one is encoded, and in any case when this function returns.
    struct ReleaseMemory {
        const std::function<void()> &released;
        bool done = false;
        void now()
        {
            if (!done && released) {
                released();
            }
            done = true;
        }
        ~ReleaseMemory() { now(); }
    } releaseMemory{ released };

    if (!m_ok || !frame) {
        return false;
    }

    // Drop-frame logic: skip every 1001st frame for NTSC conversion (e.g., 30→29.97, 60→59.94)
    if (m_useDropFrame) {
        if (++m_dropFrameCounter % 1001 == 0) {
            // This frame is dropped - skip encoding it entirely
            return true;
        }
    }

    if (frame->format == m_inputPixelFormat) {
        if (!convertFrame(m_outputFrame, frame)) {
            m_ok = false;
            return false;
        }
        releaseMemory.now();
        frame = m_outputFrame;
    }
    frame->pts = m_frameCounter++;
    frame->quality = m_codecContext->global_quality; // the MPEG and JPEG encoders read QScale from each frame

    if (m_filterInitialized) {
        if (av_buffersrc_add_frame_flags(m_bufferSourceContext, frame, AV_BUFFERSRC_FLAG_KEEP_REF) < 0) {
            std::fprintf(stderr, "Error while feeding the filtergraph\n");
            m_ok = false;
            return false;
        }

        if (!drainFilterGraph()) {
            m_ok = false;
            return false;
        }
        return true;
    }

    m_ok = encodeFrame(frame);
    return m_ok;
}

bool SliceEncoder::drainFilterGraph()
{
    while (true) {
        const int ret = av_buffersink_get_frame(m_bufferSinkContext, m_filteredFrame);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
            break;
        }
        if (ret < 0) {
            std::fprintf(stderr, "Error while reading from the filtergraph\n");
            return false;
        }
        if (!encodeFrame(m_filteredFrame)) {
            av_frame_unref(m_filteredFrame);
            return false;
        }
        av_frame_unref(m_filteredFrame);
    }
    return true;
}

bool SliceEncoder::flushFilterGraph()
{
    if (!m_filterInitialized) {
        return true;
    }

    if (av_buffersrc_add_frame_flags(m_bufferSourceContext, nullptr, 0) < 0) {
        std::fprintf(stderr, "Error while flushing the filtergraph\n");
        return false;
    }

    return drainFilterGraph();
}

bool SliceEncoder::isOk() const
{
    return m_ok;
}

bool SliceEncoder::usingNvencHardwareFrames() const
{
    return m_usingNvencHardwareFrames;
}

bool SliceEncoder::nvencHardwareFramesRequestedByUser() const
{
    return m_nvencHardwareFrames;
}

bool SliceEncoder::drain()
{
    stopWorker();
    if (m_ok && !m_drained) {
        m_drained = true;
        m_ok = flushFilterGraph() && encodeFrame(nullptr) && av_write_trailer(m_formatContext) >= 0;
    }
    return m_ok;
}

bool SliceEncoder::encodeStill(const std::filesystem::path &filename,
    AVCodecID codec,
    int width,
    int height,
    const unsigned char *bgrPixels,
    const std::function<void()> &released,
    int quality,
    const std::filesystem::path &parameterFile)
{
    SliceEncoder encoder;
    encoder.setDesiredCodec(codec);
    encoder.setFrameRate(1, 1);
    if (codec == AV_CODEC_ID_MJPEG) {
        encoder.setConstantQuality(quality);
    }
    encoder.setParameterFile(parameterFile);
    encoder.setInputPixelFormat(AV_PIX_FMT_BGR24);
    encoder.init(filename, width, height, 1); // encodeNow() fails when this has failed
    const FramePtr frame = wrapPixels(AV_PIX_FMT_BGR24, width, height, bgrPixels);
    return encoder.encodeNow(frame.get(), released) && encoder.drain();
}

bool SliceEncoder::convertFrame(AVFrame *outFrame, AVFrame *inFrame)
{
    int ret = av_frame_make_writable(outFrame);
    if (ret < 0) {
        std::fprintf(stderr, "Error making frame writable\n");
        return false;
    }

    // Zero-copy vertical flip: point to the last row and use negative line size.
    // This is the original technique and has zero CPU overhead.
    inFrame->data[0] += inFrame->linesize[0] * (m_height - 1);
    inFrame->linesize[0] = -inFrame->linesize[0];

    // sws_scale_frame is a multi-threaded alternative to sws_scale that provides
    // better performance for large frames (4K/8K) by utilizing multiple CPU cores.
    ret = sws_scale_frame(m_swsContext, outFrame, inFrame);
    if (ret < 0) {
        std::fprintf(stderr, "Failed to convert frame %d: %s\n", m_frameCounter, av_err2str(ret));
        return false;
    }
    return true;
}

bool SliceEncoder::encodeFrame(AVFrame *frame)
{
    AVFrame *frameToEncode = frame;
    AVFrame *hardwareFrame = nullptr;

    if (frame && m_usingHardwareFrames && !frame->hw_frames_ctx) {
        hardwareFrame = av_frame_alloc();
        if (!hardwareFrame) {
            std::fprintf(stderr, "Could not allocate hardware frame for encoder upload\n");
            return false;
        }

        int uploadRet = av_hwframe_get_buffer(m_encoderHardwareFramesContext, hardwareFrame, 0);
        if (uploadRet < 0) {
            std::fprintf(stderr, "Could not allocate hardware frame buffer for encoder upload: %s\n", av_err2str(uploadRet));
            av_frame_free(&hardwareFrame);
            return false;
        }

        uploadRet = av_hwframe_transfer_data(hardwareFrame, frame, 0);
        if (uploadRet < 0) {
            std::fprintf(stderr, "Could not upload frame to hardware for encoder: %s\n", av_err2str(uploadRet));
            av_frame_free(&hardwareFrame);
            return false;
        }
        hardwareFrame->pts = frame->pts;
        frameToEncode = hardwareFrame;
    }

    int ret = avcodec_send_frame(m_codecContext, frameToEncode);
    if (hardwareFrame) {
        av_frame_free(&hardwareFrame);
    }
    if (ret < 0) {
        std::fprintf(stderr, "Error sending frame for encoding: %s\n", av_err2str(ret));
        return false;
    }

    while (ret >= 0) {
        ret = avcodec_receive_packet(m_codecContext, m_packet);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
            return true;
        }
        if (ret < 0) {
            std::fprintf(stderr, "Error during encoding: %s\n", av_err2str(ret));
            return false;
        }

        if (m_packet->duration <= 0) {
            m_packet->duration = 1;
        }
        if (frame && m_frameSizeCapActive) {
            applyFrameSizeCap(frame);
        }
        av_packet_rescale_ts(m_packet, m_codecContext->time_base, m_stream->time_base);
        m_packet->stream_index = m_stream->index;
        ret = av_interleaved_write_frame(m_formatContext, m_packet);
        av_packet_unref(m_packet);
        if (ret < 0) {
            std::fprintf(stderr, "Error writing encoded packet: %s\n", av_err2str(ret));
            return false;
        }
    }

    return true;
}

// Encodes the frame again at QP +3, +6, ... (at most 63) while its packet in m_packet is
// larger than the cap. Frames under the cap keep the packet of the configured QP. When the
// cap cannot be applied it is switched off and m_packet is written as it is.
void SliceEncoder::applyFrameSizeCap(const AVFrame *frame)
{
    if (m_packet->pts != frame->pts) {
        disableFrameSizeCap("the encoder returned a packet for another frame");
        return;
    }
    ++m_frameSizeCapFrames;
    if (m_packet->size <= m_frameSizeCapBytes) {
        return;
    }

    ++m_frameSizeCapFramesOver;
    m_frameSizeCapLargestBase = std::max<std::int64_t>(m_frameSizeCapLargestBase, m_packet->size);
    int qp = m_frameSizeCapBaseQp;
    while (m_frameSizeCapActive && m_packet->size > m_frameSizeCapBytes && qp < apvMaxQp) {
        const int nextQp = std::min(apvMaxQp, qp + apvFrameSizeCapQpStep);
        AVCodecContext *context = frameSizeCapContext(nextQp);
        if (!context) {
            break;
        }
        int ret = avcodec_send_frame(context, frame);
        if (ret >= 0) {
            ret = avcodec_receive_packet(context, m_frameSizeCapPacket);
        }
        if (ret == AVERROR(EAGAIN)) {
            disableFrameSizeCap(std::format("the encoder for QP {} held the frame back", nextQp));
            break;
        }
        if (ret < 0) {
            disableFrameSizeCap(std::format("encoding at QP {} failed: {}", nextQp, av_err2str(ret)));
            break;
        }
        qp = nextQp;
        av_packet_unref(m_packet);
        av_packet_move_ref(m_packet, m_frameSizeCapPacket);
        if (m_packet->duration <= 0) {
            m_packet->duration = 1;
        }
    }
    m_frameSizeCapHighestQp = std::max(m_frameSizeCapHighestQp, qp);
    if (m_packet->size > m_frameSizeCapBytes) {
        ++m_frameSizeCapFramesStillOver;
    }
}

// The encoder for a raised QP: the same codec and options as the main one except "qp".
AVCodecContext *SliceEncoder::frameSizeCapContext(int qp)
{
    if (const auto it = m_frameSizeCapContexts.find(qp); it != m_frameSizeCapContexts.end()) {
        return it->second;
    }

    const AVCodec *codec = m_codecContext->codec;
    AVCodecContext *context = avcodec_alloc_context3(codec);
    if (!context) {
        disableFrameSizeCap(std::format("could not allocate the encoder for QP {}", qp));
        return nullptr;
    }
    // Only the fields setupCodec sets before avcodec_open2.
    context->width = m_codecContext->width;
    context->height = m_codecContext->height;
    context->pix_fmt = m_codecContext->pix_fmt;
    context->time_base = m_codecContext->time_base;
    context->framerate = m_codecContext->framerate;
    context->sample_aspect_ratio = m_codecContext->sample_aspect_ratio;
    context->thread_count = m_codecContext->thread_count;
    context->flags = m_codecContext->flags;
    context->gop_size = m_codecContext->gop_size;
    context->max_b_frames = m_codecContext->max_b_frames;

    AVDictionary *options = nullptr;
    av_dict_copy(&options, m_frameSizeCapOptions, 0);
    av_dict_set(&options, "qp", toString(qp).c_str(), 0);
    const int ret = avcodec_open2(context, codec, &options);
    av_dict_free(&options);
    if (ret < 0) {
        avcodec_free_context(&context);
        disableFrameSizeCap(std::format("could not open the encoder for QP {}: {}", qp, av_err2str(ret)));
        return nullptr;
    }

    // The stream header is written from the main encoder, so frames of other QPs may only be
    // mixed in when their encoder gives the same header.
    const bool sameExtradata = context->extradata_size == m_codecContext->extradata_size
        && (context->extradata_size == 0
            || std::memcmp(context->extradata, m_codecContext->extradata, static_cast<size_t>(context->extradata_size)) == 0);
    if (!sameExtradata) {
        avcodec_free_context(&context);
        disableFrameSizeCap(std::format("the encoder for QP {} gives a different stream header", qp));
        return nullptr;
    }

    std::fprintf(stderr, "APV frame size cap: opened encoder for QP %d\n", qp);
    m_frameSizeCapContexts.emplace(qp, context);
    return context;
}

void SliceEncoder::disableFrameSizeCap(const std::string &reason)
{
    m_frameSizeCapActive = false;
    std::fprintf(stderr, "Warning: APV frame size cap switched off: %s; the remaining frames are encoded at QP %d only\n",
        reason.c_str(), m_frameSizeCapBaseQp);
}

bool SliceEncoder::allocateBuffers()
{
    if (m_frameSizeCapActive) {
        m_frameSizeCapPacket = av_packet_alloc();
        if (!m_frameSizeCapPacket) {
            std::fprintf(stderr, "Could not allocate packet\n");
            return false;
        }
    }

    m_packet = av_packet_alloc();
    if (!m_packet) {
        std::fprintf(stderr, "Could not allocate packet\n");
        return false;
    }

    m_outputFrame = av_frame_alloc();
    if (!m_outputFrame) {
        std::fprintf(stderr, "Could not allocate output frame\n");
        return false;
    }
    m_outputFrame->format = encoderPixelFormat();
    m_outputFrame->width = m_width;
    m_outputFrame->height = m_height;
    if (av_frame_get_buffer(m_outputFrame, 0) < 0) {
        std::fprintf(stderr, "Could not allocate output frame buffer\n");
        return false;
    }

    m_filteredFrame = av_frame_alloc();
    if (!m_filteredFrame) {
        std::fprintf(stderr, "Could not allocate filter frame\n");
        return false;
    }

    return true;
}

bool SliceEncoder::setupCodec(unsigned int maxEncoderThreads, AVDictionary **codecOptions)
{
    unsigned int numberOfThreads = std::max(2u, std::thread::hardware_concurrency());
    numberOfThreads = std::min(numberOfThreads, std::max(1u, maxEncoderThreads));
    if (m_codecContext->codec_id == AV_CODEC_ID_HEVC) {
        numberOfThreads = std::min(numberOfThreads, 16u);
    }
    const char *encoderName = m_codecContext->codec && m_codecContext->codec->name ? m_codecContext->codec->name : "";
    const bool isNvenc = (std::strcmp(encoderName, "h264_nvenc") == 0) || (std::strcmp(encoderName, "hevc_nvenc") == 0);

    m_codecContext->width = m_width;
    m_codecContext->height = m_height;
    if (isNvenc) {
        std::fprintf(stderr, "NVENC selected; encoder thread count is handled by the hardware encoder.\n");
    }
    else {
        m_codecContext->thread_count = static_cast<int>(numberOfThreads);
        if (isMovieCodec(m_codecContext->codec_id)) {
            std::fprintf(stderr, "Encoder using %u thread(s)\n", numberOfThreads);
        }
    }
    m_codecContext->time_base = AVRational{ m_outputFrameRateNum, m_outputFrameRateDen };
    m_codecContext->framerate = AVRational{ m_outputFrameRateDen, m_outputFrameRateNum };
    m_stream->time_base = AVRational{ m_outputFrameRateNum, m_outputFrameRateDen };

    // Pass input framerate to FFmpeg encoder for proper timing
    const std::string inputFpsString = toString(m_inputFrameRateNum) + "/" + toString(m_inputFrameRateDen);
    av_dict_set(codecOptions, "framerate", inputFpsString.c_str(), 0);
    m_codecContext->pix_fmt = m_encodingBitDepth >= 10 && codecSupports10Bit(m_codecContext->codec_id) ? AV_PIX_FMT_YUV420P10 : AV_PIX_FMT_YUV420P;
    m_codecContext->sample_aspect_ratio = AVRational{ 1, 1 };
    m_codecContext->max_b_frames = 0;
    m_codecContext->delay = 0;
    setCodecOption(codecOptions, "bf", "0");

    if (m_controllerUseOnlyIframes) {
        m_codecContext->gop_size = 1;
        setCodecOption(codecOptions, "strict-gop", "1");
        setCodecOption(codecOptions, "no-scenecut", "1");
    }
    else {
        m_codecContext->gop_size = std::clamp(m_controllerGopSize, 1, 60);
    }
    m_codecContext->trellis = 1;

    if (m_constantQuality >= 0) {
        const auto [minQuality, maxQuality] = qualityRangeForEncoder(m_codecContext->codec_id, encoderName);
        const int clamped = std::clamp(m_constantQuality, minQuality, maxQuality);
        if (clamped != m_constantQuality) {
            std::fprintf(stderr, "Warning: quality %d is outside %d..%d for %s; using %d\n",
                m_constantQuality, minQuality, maxQuality, encoderName, clamped);
            m_constantQuality = clamped;
        }
    }

    if (m_formatContext->oformat->flags & AVFMT_GLOBALHEADER) {
        m_codecContext->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }

    if (m_constantQuality < 0) {
        // Only when no quality was set: a fixed bitrate of 6 bits per pixel.
        constexpr int bitsPerPixel = 6;
        const int rate = bitsPerPixel * m_width * m_height;
        m_codecContext->bit_rate = rate;
        m_codecContext->rc_min_rate = rate;
        m_codecContext->rc_max_rate = rate;
        m_codecContext->rc_buffer_size = 2 * rate;
        m_codecContext->rc_max_available_vbv_use = 0.8f;
    }
    else if (m_codecContext->codec_id != AV_CODEC_ID_H264 && m_codecContext->codec_id != AV_CODEC_ID_HEVC
             && m_codecContext->codec_id != AV_CODEC_ID_FFV1
#if CSLICE_HAS_APV
             && m_codecContext->codec_id != AV_CODEC_ID_APV
#endif
             ) {
        m_codecContext->flags |= AV_CODEC_FLAG_QSCALE;
        m_codecContext->global_quality = FF_QP2LAMBDA * m_constantQuality;
        if (qualityRangeForEncoder(m_codecContext->codec_id, encoderName).first == 1) {
            m_codecContext->qmin = 1; // the MPEG and JPEG encoders would use 2 for QScale 1
        }
    }

    if (m_codecContext->codec_id == AV_CODEC_ID_H264 || m_codecContext->codec_id == AV_CODEC_ID_HEVC) {
        const bool isLibx = (std::strcmp(encoderName, "libx264") == 0) || (std::strcmp(encoderName, "libx265") == 0);
        if (isLibx && m_constantQuality >= 0) {
            setCodecOption(codecOptions, "crf", toString(m_constantQuality));
            setCodecOption(codecOptions, "tune", libxTuneName(m_libxTune));
        }
        if (isLibx && m_codecContext->codec_id == AV_CODEC_ID_H264) {
            // High is 8-bit only; 10-bit 4:2:0 needs High 10.
            const bool tenBit = m_codecContext->pix_fmt == AV_PIX_FMT_YUV420P10;
            setCodecOption(codecOptions, "profile", tenBit ? "high10" : "high");
        }
        if (isLibx) {
            setCodecOption(codecOptions, "preset", m_preset);
        }
        if (isNvenc) {
            if (m_encodingBitDepth >= 10) {
                m_codecContext->pix_fmt = AV_PIX_FMT_P010;
            }
            setCodecOption(codecOptions, "preset", nvencPresetName(m_preset));
            setCodecOption(codecOptions, "rc", "constqp");
            if (m_constantQuality >= 0) {
                setCodecOption(codecOptions, "qp", toString(m_constantQuality));
            }
            setCodecOption(codecOptions, "tune", nvencTuneName(m_nvencTune));
            if (m_controllerUseOnlyIframes) {
                setCodecOption(codecOptions, "g", "0");
                setCodecOption(codecOptions, "rc-lookahead", "0");
                setCodecOption(codecOptions, "spatial-aq", "0");
                setCodecOption(codecOptions, "temporal-aq", "0");
            }
            setCodecOption(codecOptions, "bf", "0");
            setCodecOption(codecOptions, "b_ref_mode", "0");
            // Smaller pictures are encoded quickly enough by one encoder.
            constexpr int minHeightToSplit = 2112;
            if (m_nvencSplitPictures && m_codecContext->codec_id == AV_CODEC_ID_HEVC && m_height >= minHeightToSplit) {
                setCodecOption(codecOptions, "split_encode_mode", "2");
            }
        }
        if (std::strcmp(encoderName, "libx265") == 0) {
            if (m_controllerUseOnlyIframes) {
                setCodecOption(codecOptions, "x265-params", "keyint=1");
            }
            // This is the number of frames that x265 encodes at the same time. Let it choose
            // the number that suits its threads.
            m_codecContext->thread_count = 0;
            std::string x265Params = std::format("pools={}", numberOfThreads);
            setCodecOption(codecOptions, "x265-params", x265Params);
            std::fprintf(stderr, "x265 params: %s\n", x265Params.c_str());
        }
    }
    else if (m_codecContext->codec_id == AV_CODEC_ID_VP8) {
        if (m_constantQuality < 0) {
            setCodecOption(codecOptions, "quality", "realtime");
            setCodecOption(codecOptions, "bufsize", toString(m_codecContext->rc_buffer_size));
            setCodecOption(codecOptions, "vb", toString(static_cast<int>(m_codecContext->bit_rate)));
        }
        else {
            setCodecOption(codecOptions, "crf", toString(m_constantQuality));
        }
        setCodecOption(codecOptions, "threads", toString(static_cast<int>(numberOfThreads)));
        setCodecOption(codecOptions, "end-usage", "cbr");
        setCodecOption(codecOptions, "frame-parallel", "1");
        setCodecOption(codecOptions, "passes", "1");
        setCodecOption(codecOptions, "profile", "1");
        setCodecOption(codecOptions, "cpu-used", "0");
    }
    else if (m_codecContext->codec_id == AV_CODEC_ID_VP9) {
        if (m_constantQuality < 0) {
            setCodecOption(codecOptions, "quality", "realtime");
            setCodecOption(codecOptions, "bufsize", toString(m_codecContext->rc_buffer_size));
            setCodecOption(codecOptions, "vb", toString(static_cast<int>(m_codecContext->bit_rate)));
        }
        else {
            setCodecOption(codecOptions, "crf", toString(m_constantQuality));
            setCodecOption(codecOptions, "b:v", "0");
        }
        setCodecOption(codecOptions, "threads", toString(static_cast<int>(numberOfThreads)));
        setCodecOption(codecOptions, "speed", "2");
        setCodecOption(codecOptions, "frame-parallel", "1");
        // libvpx "tile-columns" is log2 of the tile column count and only accepts 0..6.
        // Aim for roughly one tile column per two threads.
        const int log2TileColumns = std::clamp(static_cast<int>(std::bit_width(std::max(1u, numberOfThreads / 2))) - 1, 0, 6);
        setCodecOption(codecOptions, "tile-columns", toString(log2TileColumns));
        setCodecOption(codecOptions, "auto-alt-ref", "1");
        setCodecOption(codecOptions, "lag-in-frames", "25");
        setCodecOption(codecOptions, "cpu-used", "0");
    }
    else if (m_codecContext->codec_id == AV_CODEC_ID_PRORES) {
        // prores_ks reads its private "profile" option, not AVCodecContext::profile. The
        // 4444 profiles take 4:4:4 input, the others 4:2:2; ProRes is always 10-bit here.
        const std::string profile = proresProfileName(m_codecProfile);
        setCodecOption(codecOptions, "profile", profile);
        m_codecContext->pix_fmt = profile.starts_with("4444") ? AV_PIX_FMT_YUV444P10 : AV_PIX_FMT_YUV422P10;
        std::fprintf(stderr, "ProRes profile: %s\n", profile.c_str());
    }
    else if (m_codecContext->codec_id == AV_CODEC_ID_HAP) {
        m_codecContext->pix_fmt = AV_PIX_FMT_RGBA;
        const std::string format = toLower(m_codecProfile);
        setCodecOption(codecOptions, "format", format == "hap_alpha" || format == "hap_q" ? format : "hap");
    }
    else if (m_codecContext->codec_id == AV_CODEC_ID_PNG) {
        m_codecContext->pix_fmt = AV_PIX_FMT_RGBA;
    }
    else if (m_codecContext->codec_id == AV_CODEC_ID_MJPEG) {
        m_codecContext->pix_fmt = AV_PIX_FMT_YUVJ420P;
    }
    else if (m_codecContext->codec_id == AV_CODEC_ID_TARGA) {
        m_codecContext->pix_fmt = AV_PIX_FMT_BGRA;
    }
    else if (m_codecContext->codec_id == AV_CODEC_ID_MPEG1VIDEO) {
        m_codecContext->mb_decision = 2;
    }
    else if (m_codecContext->codec_id == AV_CODEC_ID_FFV1) {
        // FFV1 configuration - lossless codec with configurable version level
        // level 3 is the default (newest features), can be overridden via Parameter JSON
        setCodecOption(codecOptions, "level", "3");
        setCodecOption(codecOptions, "threads", toString(static_cast<int>(numberOfThreads)));
    }
#if CSLICE_HAS_APV
    else if (m_codecContext->codec_id == AV_CODEC_ID_APV) {
        // APV is an intra-only professional codec. It has no inter prediction,
        // so every frame is a keyframe regardless of the GOP setting, and it
        // supports only 10/12-bit 4:2:2, 4:4:4 and gray formats - notably not
        // the 8-bit 4:2:0 format used as the shared default above.
        // The chroma format ("422" or "444") and the bit depth together select the APV
        // profile (422-10, 422-12, 444-10, 444-12).
        m_codecContext->gop_size = 1;
        const bool chroma444 = toLower(m_codecProfile) == "444";
        const bool bits12 = m_encodingBitDepth >= 12;
        m_codecContext->pix_fmt = chroma444 ? (bits12 ? AV_PIX_FMT_YUV444P12LE : AV_PIX_FMT_YUV444P10LE)
                                            : (bits12 ? AV_PIX_FMT_YUV422P12LE : AV_PIX_FMT_YUV422P10LE);
        std::fprintf(stderr, "APV profile: %s-%d\n", chroma444 ? "444" : "422", bits12 ? 12 : 10);

        // apv_vulkan is a hardware encoder taking vulkan frames; it accepts a
        // wider qp range and has no preset or CPU thread options. The liboapv
        // software encoder has "preset" and a 0..63 qp range.
        const bool isVulkanApv = m_hardwareEncoderName == "apv_vulkan";

        // Tile width in pixels or "auto"; the tile height is chosen for the frame.
        const ApvTileSize tiles = apvTileSize(m_width, m_height, m_tileWidth, isVulkanApv);
        if (tiles.invalid) {
            std::fprintf(stderr, "Warning: invalid APV tile width '%s'; using auto\n", m_tileWidth.c_str());
        }
        else if (!tiles.automatic && tiles.width > 0 && tiles.width != tiles.requestedWidth) {
            std::fprintf(stderr, "APV tile width %d is outside the encoder's limits for %dx%d; using %d\n",
                tiles.requestedWidth, m_width, m_height, tiles.width);
        }
        const int tileWidth = tiles.width;
        const int tileHeight = tiles.height;
        const bool unconst = tiles.unconstProfile;

        if (isVulkanApv) {
            if (m_constantQuality >= 0) {
                setCodecOption(codecOptions, "qp", toString(std::clamp(m_constantQuality, 0, 255)));
            }
            if (tileWidth > 0) {
                // apv_vulkan takes the tile size in macroblocks.
                setCodecOption(codecOptions, "tile_width", toString(tileWidth / 16));
                setCodecOption(codecOptions, "tile_height", toString(tileHeight / 16));
            }
        }
        else {
            setCodecOption(codecOptions, "preset", apvPresetName(m_preset));
            if (m_constantQuality >= 0) {
                setCodecOption(codecOptions, "qp", toString(std::clamp(m_constantQuality, 0, 63)));
            }
            setCodecOption(codecOptions, "threads", toString(static_cast<int>(numberOfThreads)));
            if (tileWidth > 0) {
                std::string params = std::format("tile-w={}:tile-h={}", tileWidth, tileHeight);
                if (unconst) {
                    const std::string profile = std::format("{}-{}-UNCONST", chroma444 ? "444" : "422", bits12 ? 12 : 10);
                    params = std::format("profile={}:{}", profile, params);
                    std::fprintf(stderr, "APV profile: %s (tiles outside the APV standard limits)\n", profile.c_str());
                }
                setCodecOption(codecOptions, "oapv-params", params);
            }
        }
        if (tileWidth > 0) {
            // The encoders enlarge tiles that would give more tiles per frame than they
            // support (64x64 with the patched FFmpeg, otherwise 20x20).
            std::fprintf(stderr, "APV tile size: %dx%d (%dx%d tiles)%s\n", tileWidth, tileHeight,
                tiles.columns, tiles.rows, tiles.automatic ? " (auto)" : "");
            if (apvTileSizeIsNonStandard(m_width, m_height, tileWidth, tileHeight)) {
                std::fprintf(stderr, "APV tiles are outside the APV standard limits; the output needs a decoder that supports them (the patched FFmpeg)\n");
            }
        }
        else {
            std::fprintf(stderr, "APV tile size: chosen by the encoder\n");
        }

        if (m_maxBitrateMBps > 0) {
            if (isVulkanApv) {
                std::fprintf(stderr, "Warning: the APV frame size cap is not supported by apv_vulkan; no cap is applied\n");
            }
            else if (m_constantQuality < 0) {
                std::fprintf(stderr, "Warning: the APV frame size cap needs a QP; no cap is applied\n");
            }
            else {
                const double fps = static_cast<double>(m_outputFrameRateDen) / static_cast<double>(m_outputFrameRateNum);
                m_frameSizeCapBytes = static_cast<std::int64_t>(static_cast<double>(m_maxBitrateMBps) * 1e6 / fps);
                m_frameSizeCapBaseQp = std::clamp(m_constantQuality, 0, apvMaxQp);
                m_frameSizeCapHighestQp = m_frameSizeCapBaseQp;
                m_frameSizeCapActive = m_frameSizeCapBaseQp < apvMaxQp;
                std::fprintf(stderr, "APV frame size cap: %d MB/s, %.2f MB per frame at %.3f fps; larger frames are encoded again at QP +%d steps up to %d\n",
                    m_maxBitrateMBps, megabytes(m_frameSizeCapBytes), fps, apvFrameSizeCapQpStep, apvMaxQp);
            }
        }
    }
#endif

    setupOptionsFromJson(codecOptions);
    return true;
}

bool SliceEncoder::nvencHardwareFramesRequested() const
{
    if ((!m_nvencHardwareFrames && !m_nvencDevice) || !m_codecContext || !m_codecContext->codec) {
        return false;
    }

    const char *encoderName = m_codecContext->codec->name ? m_codecContext->codec->name : "";
    return std::strcmp(encoderName, "h264_nvenc") == 0 || std::strcmp(encoderName, "hevc_nvenc") == 0;
}

bool SliceEncoder::vulkanHardwareFramesRequired() const
{
    if (!m_codecContext || !m_codecContext->codec || !m_codecContext->codec->name) {
        return false;
    }
    const std::string_view encoderName = m_codecContext->codec->name;
    return encoderName.size() > 7 && encoderName.substr(encoderName.size() - 7) == "_vulkan";
}

// Creates a hardware device and frame pool of the given type and attaches it to
// the encoder. Frames are converted to the encoder's software pixel format on the
// CPU (sws) and uploaded with av_hwframe_transfer_data in encodeFrame().
bool SliceEncoder::setupHardwareFrames(AVHWDeviceType deviceType, AVPixelFormat hardwareFormat, int initialPoolSize, const char *label)
{
    const AVPixelFormat softwareFormat = m_codecContext->pix_fmt;
    const char *deviceName = av_hwdevice_get_type_name(deviceType);
    int ret = 0;
    if (deviceType == AV_HWDEVICE_TYPE_CUDA && m_nvencDevice) {
        m_encoderHardwareDeviceContext = av_buffer_ref(m_nvencDevice.get());
    }
    else {
        ret = av_hwdevice_ctx_create(&m_encoderHardwareDeviceContext, deviceType, nullptr, nullptr, 0);
    }
    if (ret < 0 || !m_encoderHardwareDeviceContext) {
        std::fprintf(stderr, "Could not create %s device for %s hardware frames: %s\n", deviceName, label, av_err2str(ret));
        return false;
    }

    m_encoderHardwareFramesContext = av_hwframe_ctx_alloc(m_encoderHardwareDeviceContext);
    if (!m_encoderHardwareFramesContext) {
        std::fprintf(stderr, "Could not allocate %s frame context for %s hardware frames\n", deviceName, label);
        av_buffer_unref(&m_encoderHardwareDeviceContext);
        return false;
    }

    AVHWFramesContext *framesContext = reinterpret_cast<AVHWFramesContext *>(m_encoderHardwareFramesContext->data);
    framesContext->format = hardwareFormat;
    framesContext->sw_format = softwareFormat;
    framesContext->width = m_width;
    framesContext->height = m_height;
    framesContext->initial_pool_size = initialPoolSize;

    ret = av_hwframe_ctx_init(m_encoderHardwareFramesContext);
    if (ret < 0) {
        std::fprintf(stderr, "Could not initialize %s frame context for %s hardware frames (%s): %s\n",
            deviceName, label, av_get_pix_fmt_name(softwareFormat), av_err2str(ret));
        av_buffer_unref(&m_encoderHardwareFramesContext);
        av_buffer_unref(&m_encoderHardwareDeviceContext);
        return false;
    }

    m_codecContext->hw_frames_ctx = av_buffer_ref(m_encoderHardwareFramesContext);
    if (!m_codecContext->hw_frames_ctx) {
        std::fprintf(stderr, "Could not attach %s frame context to %s encoder\n", deviceName, label);
        av_buffer_unref(&m_encoderHardwareFramesContext);
        av_buffer_unref(&m_encoderHardwareDeviceContext);
        return false;
    }

    m_codecContext->pix_fmt = hardwareFormat;
    m_usingHardwareFrames = true;
    std::fprintf(stderr, "%s using %s hardware frames (%s)\n", label, deviceName, av_get_pix_fmt_name(softwareFormat));
    return true;
}

void SliceEncoder::applyInputFrameRateFilter()
{
    if (m_inputFrameRateNum <= 0 || m_outputFrameRateNum <= 0) {
        return;
    }

    const double inputFps = static_cast<double>(m_inputFrameRateNum) / static_cast<double>(m_inputFrameRateDen);
    const double outputFps = static_cast<double>(m_outputFrameRateDen) / static_cast<double>(m_outputFrameRateNum);
    if (inputFps <= 0.0 || outputFps <= 0.0) {
        return;
    }

    if (std::abs(inputFps - outputFps) <= 0.001 * outputFps) {
        return;
    }

    // Check for NTSC drop-frame conversion: input/output ratio should be ~1000/1001
    // This covers: 30→29.97, 60→59.94, etc.
    const double ratio = outputFps / inputFps;
    const double targetRatio = 1000.0 / 1001.0;
    if (std::abs(ratio - targetRatio) < 0.001) {
        m_useDropFrame = true;
        m_dropFrameCounter = 0;
        std::fprintf(stderr,
            "Input frame rate %.6f will be converted to output %.6f using drop-frame (drop 1 in every 1001 frames)\n",
            inputFps,
            outputFps);
        return;
    }

    // Note: Automatic fps filter for non-NTSC frame rate differences has been removed.
    // NTSC drop-frame conversion (30→29.97, 60→59.94) is still handled above via m_useDropFrame.
    // Manual filters can still be specified via parameter files (videoFilters array).
}

bool SliceEncoder::setupFilters()
{
    if (m_filter.empty()) {
        return true;
    }
    char src_args[512];
    int ret = 0;
    const char* failedStep = nullptr;

    const AVFilter* bufferSource = avfilter_get_by_name("buffer");
    const AVFilter* bufferSink = avfilter_get_by_name("buffersink");

    AVFilterInOut* outputs = avfilter_inout_alloc();
    AVFilterInOut* inputs = avfilter_inout_alloc();
    m_filterGraph = avfilter_graph_alloc();
    // Create the expected array containing your destination pixel format terminated by AV_PIX_FMT_NONE
    enum AVPixelFormat allowed_pix_fmts[] = { m_codecContext->pix_fmt, AV_PIX_FMT_NONE };

    // Convert the enum format (e.g., AV_PIX_FMT_YUV420P or AV_PIX_FMT_CUDA) safely to a string string
    const char* pix_fmt_name = av_get_pix_fmt_name(m_codecContext->pix_fmt);
    if (!pix_fmt_name) {
        ret = AVERROR(EINVAL);
        failedStep = "av_get_pix_fmt_name (invalid pixel format)";
        goto end;
    }

    if (!outputs || !inputs || !m_filterGraph) {
        ret = AVERROR(ENOMEM);
        failedStep = "allocation of filter graph/in-out";
        goto end;
    }

    // Multi-thread the filter graph (Crucial for software fallback steps)
    m_filterGraph->nb_threads = 0; // 0 auto-detects optimal CPU thread count

    if (m_inputFrameRateNum <= 0 || m_inputFrameRateDen <= 0) {
        std::fprintf(stderr,
            "Warning: invalid input frame rate %d/%d before filter setup; falling back to output %d/%d\n",
            m_inputFrameRateNum, m_inputFrameRateDen, m_outputFrameRateNum, m_outputFrameRateDen);
    }
    if (m_codecContext->sample_aspect_ratio.num <= 0 || m_codecContext->sample_aspect_ratio.den <= 0) {
        std::fprintf(stderr, "Warning: invalid sample_aspect_ratio before filter setup; falling back to 1/1\n");
        m_codecContext->sample_aspect_ratio = AVRational{ 1, 1 };
    }

    // Configure Buffer Source Args
    std::snprintf(src_args,
        sizeof(src_args),
        "video_size=%dx%d:pix_fmt=%d:time_base=%d/%d:pixel_aspect=%d/%d",
        m_codecContext->width,
        m_codecContext->height,
        m_codecContext->pix_fmt,
        m_inputFrameRateNum,
        m_inputFrameRateDen,
        m_codecContext->sample_aspect_ratio.num,
        m_codecContext->sample_aspect_ratio.den);

    std::fprintf(stderr, "[setupFilters] buffersrc args: %s\n", src_args);
    std::fprintf(stderr, "[setupFilters] filter description: '%s'\n", m_filter.c_str());

    ret = avfilter_graph_create_filter(&m_bufferSourceContext, bufferSource, "in", src_args, nullptr, m_filterGraph);
    if (ret < 0) {
        failedStep = "avfilter_graph_create_filter(buffer source)";
        goto end;
    }

    // 4. Configure Buffer Sink using the modern string-based format option
    m_bufferSinkContext = avfilter_graph_alloc_filter(m_filterGraph, bufferSink, "out");
    if (!m_bufferSinkContext) {
        ret = AVERROR(ENOMEM);
        failedStep = "avfilter_graph_alloc_filter(buffer sink)";
        goto end;
    }

    // Modern FFmpeg handles format limitations via standard string parsing
    ret = av_opt_set(m_bufferSinkContext, "pixel_formats", pix_fmt_name, AV_OPT_SEARCH_CHILDREN);
    if (ret < 0) {
        failedStep = "av_opt_set(pixel_formats)";
        goto end;
    }

    // Finalize initialization with options cleanly attached
    ret = avfilter_init_str(m_bufferSinkContext, nullptr);
    if (ret < 0) {
        failedStep = "avfilter_init_str(buffer sink)";
        goto end;
    }

    // Connect the Graph Structs
    outputs->name = av_strdup("in");
    outputs->filter_ctx = m_bufferSourceContext;
    outputs->pad_idx = 0;
    outputs->next = nullptr;

    inputs->name = av_strdup("out");
    inputs->filter_ctx = m_bufferSinkContext;
    inputs->pad_idx = 0;
    inputs->next = nullptr;

    ret = avfilter_graph_parse_ptr(m_filterGraph, m_filter.c_str(), &inputs, &outputs, nullptr);
    if (ret < 0) {
        failedStep = "avfilter_graph_parse_ptr";
        goto end;
    }

    // Hardware device context initialization block
    if (m_hardwareFilterDeviceType != AV_HWDEVICE_TYPE_NONE) {
        ret = av_hwdevice_ctx_create(&m_hardwareFilterDeviceContext, m_hardwareFilterDeviceType, m_hardwareFilterDeviceId.c_str(), nullptr, 0);
        if (ret < 0) {
            failedStep = "av_hwdevice_ctx_create";
            goto end;
        }

        // FIX: hw_device_ctx is a property of the filters inside the graph, not the graph itself.
        for (unsigned int i = 0; i < m_filterGraph->nb_filters; ++i) {
            m_filterGraph->filters[i]->hw_device_ctx = av_buffer_ref(m_hardwareFilterDeviceContext);
            if (!m_filterGraph->filters[i]->hw_device_ctx) {
                ret = AVERROR(ENOMEM);
                failedStep = "av_buffer_ref(hw_device_ctx)";
                goto end;
            }
        }
    }

    ret = avfilter_graph_config(m_filterGraph, nullptr);
    if (ret < 0) {
        failedStep = "avfilter_graph_config";
    }

end:
    avfilter_inout_free(&inputs);
    avfilter_inout_free(&outputs);
    if (ret < 0) {
        std::fprintf(stderr,
            "Failed to initialize video filter '%s' at step '%s': %s\n",
            m_filter.c_str(),
            failedStep ? failedStep : "unknown",
            av_err2str(ret));
        return false;
    }

    m_filterInitialized = true;
    return true;
}

void SliceEncoder::startWorker()
{
    stopWorker();
    m_processedFrames = 0;
    m_workerRunning = true;
    m_workerThread = std::thread(&SliceEncoder::workerLoop, this);
}

// Returns when all queued frames are encoded.
void SliceEncoder::stopWorker()
{
    if (!m_workerThread.joinable()) {
        return;
    }

    {
        std::lock_guard<std::mutex> lock(m_workerMutex);
        m_workerRunning = false;
    }
    m_workerStart.notify_one();
    m_workerThread.join();
}

void SliceEncoder::workerLoop()
{
    while (true) {
        QueuedFrame frame;
        {
            std::unique_lock<std::mutex> lock(m_workerMutex);
            m_workerStart.wait(lock, [this]() {
                return !m_workerRunning || !m_queue.empty();
            });
            if (m_queue.empty()) {
                return;
            }
            frame = std::move(m_queue.front());
            m_queue.pop_front();
        }
        // After an error the remaining frames are only given back.
        encodeNow(frame.frame.get(), frame.released);
        ++m_processedFrames;
    }
}

void SliceEncoder::setupOptionsFromJson(AVDictionary **codecOptions)
{
    if (m_parameterFile.empty()) {
        return;
    }

    QFile file(QString::fromStdWString(m_parameterFile.wstring()));
    if (!file.open(QIODevice::ReadOnly)) {
        std::fprintf(stderr, "Could not open parameter file '%s'\n", pathToUtf8(m_parameterFile).c_str());
        return;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        std::fprintf(stderr, "Could not parse parameter file '%s': %s\n", pathToUtf8(m_parameterFile).c_str(), parseError.errorString().toUtf8().constData());
        return;
    }

    const QJsonObject root = document.object().value(QStringLiteral("codecParameters")).toObject();
    for (const QJsonValue &value : root.value(QStringLiteral("options")).toArray()) {
        const QJsonObject option = value.toObject();
        const QByteArray name = option.value(QStringLiteral("name")).toString().toUtf8();
        const QByteArray optionValue = option.value(QStringLiteral("value")).toString().toUtf8();
        if (!name.isEmpty() && !optionValue.isEmpty()) {
            std::fprintf(stderr, "AVOption -%s %s\n", name.constData(), optionValue.constData());
            av_dict_set(codecOptions, name.constData(), optionValue.constData(), 0);
        }
    }

    for (const QJsonValue &value : root.value(QStringLiteral("pixelFormats")).toArray()) {
        const QByteArray pixelFormatName = value.toString().toUtf8();
        const AVPixelFormat pixelFormat = av_get_pix_fmt(pixelFormatName.constData());
        if (pixelFormat != AV_PIX_FMT_NONE) {
            std::fprintf(stderr, "PixelFormat %s\n", pixelFormatName.constData());
            m_codecContext->pix_fmt = pixelFormat;
        }
    }

    for (const QJsonValue &value : root.value(QStringLiteral("videoFilters")).toArray()) {
        const QJsonObject filter = value.toObject();
        const QString description = filter.value(QStringLiteral("description")).toString();
        if (!description.isEmpty()) {
            m_filter = description.toStdString();
            std::fprintf(stderr, "VideoFilter Description: %s\n", m_filter.c_str());
        }
        const QString hardwareType = filter.value(QStringLiteral("hardwareType")).toString();
        if (!hardwareType.isEmpty()) {
            m_hardwareFilterDeviceType = av_hwdevice_find_type_by_name(hardwareType.toUtf8().constData());
            std::fprintf(stderr, "VideoFilter HW Type: %s\n", hardwareType.toUtf8().constData());
        }
        if (filter.contains(QStringLiteral("hardwareId"))) {
            m_hardwareFilterDeviceId = std::to_string(filter.value(QStringLiteral("hardwareId")).toInt());
            std::fprintf(stderr, "VideoFilter GPU ID: %s\n", m_hardwareFilterDeviceId.c_str());
        }
    }
}

void SliceEncoder::cleanup()
{
    drain();

    if (m_frameSizeCapBytes > 0 && m_frameSizeCapFrames > 0) {
        std::fprintf(stderr, "APV frame size cap: %d of %d frames were over %.2f MB at QP %d",
            m_frameSizeCapFramesOver, m_frameSizeCapFrames, megabytes(m_frameSizeCapBytes), m_frameSizeCapBaseQp);
        if (m_frameSizeCapFramesOver > 0) {
            std::fprintf(stderr, " (largest %.2f MB); highest QP used %d; %d frames still over the cap",
                megabytes(m_frameSizeCapLargestBase), m_frameSizeCapHighestQp, m_frameSizeCapFramesStillOver);
        }
        std::fprintf(stderr, "\n");
    }
    for (auto &[qp, context] : m_frameSizeCapContexts) {
        avcodec_free_context(&context);
    }
    m_frameSizeCapContexts.clear();
    av_dict_free(&m_frameSizeCapOptions);
    if (m_frameSizeCapPacket) {
        av_packet_free(&m_frameSizeCapPacket);
    }
    m_frameSizeCapBytes = 0;
    m_frameSizeCapActive = false;
    m_frameSizeCapFrames = 0;
    m_frameSizeCapFramesOver = 0;
    m_frameSizeCapFramesStillOver = 0;
    m_frameSizeCapLargestBase = 0;

    if (m_formatContext && !(m_formatContext->oformat->flags & AVFMT_NOFILE) && m_formatContext->pb) {
        avio_closep(&m_formatContext->pb);
    }
    if (m_filterGraph) {
        avfilter_graph_free(&m_filterGraph);
    }
    if (m_hardwareFilterDeviceContext) {
        av_buffer_unref(&m_hardwareFilterDeviceContext);
    }
    if (m_encoderHardwareFramesContext) {
        av_buffer_unref(&m_encoderHardwareFramesContext);
    }
    if (m_encoderHardwareDeviceContext) {
        av_buffer_unref(&m_encoderHardwareDeviceContext);
    }
    if (m_outputFrame) {
        av_frame_free(&m_outputFrame);
    }
    if (m_filteredFrame) {
        av_frame_free(&m_filteredFrame);
    }
    if (m_packet) {
        av_packet_free(&m_packet);
    }
    if (m_swsContext) {
        sws_freeContext(m_swsContext);
        m_swsContext = nullptr;
    }
    if (m_codecContext) {
        avcodec_free_context(&m_codecContext);
    }
    if (m_formatContext) {
        avformat_free_context(m_formatContext);
        m_formatContext = nullptr;
    }

    m_stream = nullptr;
    m_bufferSinkContext = nullptr;
    m_bufferSourceContext = nullptr;
    m_ok = false;
    m_filterInitialized = false;
    m_usingNvencHardwareFrames = false;
    m_usingHardwareFrames = false;
    m_drained = false;
}

AVCodecID codecIdFromName(std::string codecName)
{
    codecName = normalizedCodecName(std::move(codecName));
    if (codecName == "default" || codecName == "h264") return AV_CODEC_ID_H264;
    if (codecName == "mpeg 1") return AV_CODEC_ID_MPEG1VIDEO;
    if (codecName == "mpeg 2") return AV_CODEC_ID_MPEG2VIDEO;
    if (codecName == "mpeg 4") return AV_CODEC_ID_MPEG4;
    if (codecName == "h265" || codecName == "hevc" || codecName == "h265 nvenc" || codecName == "hevc nvenc") return AV_CODEC_ID_HEVC;
    if (codecName == "h264 nvenc") return AV_CODEC_ID_H264;
    if (codecName == "vp8") return AV_CODEC_ID_VP8;
    if (codecName == "vp9") return AV_CODEC_ID_VP9;
    if (codecName == "hap") return AV_CODEC_ID_HAP;
#if CSLICE_HAS_APV
    if (codecName == "apv" || codecName == "apv vulkan") return AV_CODEC_ID_APV;
#endif
    if (codecName == "prores") return AV_CODEC_ID_PRORES;
    if (codecName == "ffv1") return AV_CODEC_ID_FFV1;
    if (codecName == "png") return AV_CODEC_ID_PNG;
    if (codecName == "jpeg" || codecName == "jpg") return AV_CODEC_ID_MJPEG;
    if (codecName == "tga") return AV_CODEC_ID_TARGA;
    return AV_CODEC_ID_NONE;
}

std::vector<int> apvTileWidthOptions(bool vulkanEncoder)
{
    // apv_vulkan takes at most 32 macroblocks (512 pixels) per tile width. liboapv takes
    // tiles narrower than 256 pixels only with an UNCONST profile (the patched FFmpeg).
    if (vulkanEncoder) {
        return { 64, 128, 256, 512 };
    }
    return { 64, 128, 256, 512, 1024, 2048 };
}

int apvAutoTileWidth(int referenceWidth, int referenceHeight, bool vulkanEncoder)
{
    if (referenceWidth <= 0 || referenceHeight <= 0) {
        return 0;
    }
    const bool unconst = !vulkanEncoder && liboapvSupportsUnconst();
    for (const int option : apvTileWidthOptions(vulkanEncoder)) {
        // A width the 20x20 grid (or the encoder's limits) does not allow comes back
        // enlarged, or as {0, 0} when no tile height fits.
        const auto [width, height] = apvTileSizeForWidth(referenceWidth, referenceHeight, option, vulkanEncoder, unconst, apvMaxTileGrid);
        if (width == option && height > 0
            && apvTileCount(referenceWidth, width) <= apvMaxTileGrid && apvTileCount(referenceHeight, height) <= apvMaxTileGrid) {
            return option;
        }
    }
    // No width keeps the frame within 20x20 tiles (apv_vulkan at 7680x4320 and larger, as
    // it takes at most 256 macroblocks per tile): the widest gives the fewest tiles.
    return apvTileWidthOptions(vulkanEncoder).back();
}

ApvTileSize apvTileSize(int frameWidth, int frameHeight, const std::string &tileWidth, bool vulkanEncoder,
    int referenceWidth, int referenceHeight)
{
    ApvTileSize result;
    result.automatic = tileWidth.empty() || toLower(tileWidth) == "auto";
    if (!result.automatic) {
        char rest = 0;
        if (std::sscanf(tileWidth.c_str(), "%d%c", &result.requestedWidth, &rest) != 1
            || result.requestedWidth <= 0 || result.requestedWidth % apvMbSize != 0) {
            result.invalid = true;
            result.automatic = true;
        }
    }
    if (frameWidth <= 0 || frameHeight <= 0) {
        return result;
    }
    // Software APV needs an UNCONST profile for tiles outside the standard limits.
    const bool unconst = !vulkanEncoder && liboapvSupportsUnconst();
    int tileWidthPixels = result.requestedWidth;
    if (result.automatic) {
        const bool reference = referenceWidth > 0 && referenceHeight > 0;
        tileWidthPixels = apvAutoTileWidth(reference ? referenceWidth : frameWidth,
            reference ? referenceHeight : frameHeight, vulkanEncoder);
        if (tileWidthPixels <= 0) {
            return result;
        }
    }
    const auto [width, height] = apvTileSizeForWidth(frameWidth, frameHeight, tileWidthPixels, vulkanEncoder, unconst);
    result.width = width;
    result.height = height;
    if (width > 0) {
        result.columns = apvTileCount(frameWidth, width);
        result.rows = apvTileCount(frameHeight, height);
        result.unconstProfile = !vulkanEncoder && apvTileSizeIsNonStandard(frameWidth, frameHeight, width, height);
    }
    return result;
}

bool isMovieCodec(AVCodecID codec)
{
    return codec != AV_CODEC_ID_PNG && codec != AV_CODEC_ID_MJPEG && codec != AV_CODEC_ID_TARGA;
}

std::filesystem::path numberedOutputPath(const std::filesystem::path &output, int frameIndex)
{
    // Built from path parts, so the name never passes through the narrow code page.
    std::filesystem::path name = output.stem();
    name += std::format("_{:06}", frameIndex);
    name += output.extension();
    return output.parent_path() / name;
}

} // namespace CSlice
