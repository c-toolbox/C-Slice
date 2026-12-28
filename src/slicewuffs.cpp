/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sunden
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "slicewuffs.h"

#include "utils/pathstrings.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <functional>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <string>

#if defined(__AVX2__)
#include <immintrin.h>
#endif

#define WUFFS_IMPLEMENTATION
#define WUFFS_CONFIG__STATIC_FUNCTIONS
#define WUFFS_CONFIG__MODULES
#define WUFFS_CONFIG__MODULE__BASE
#define WUFFS_CONFIG__MODULE__ADLER32
#define WUFFS_CONFIG__MODULE__BMP
#define WUFFS_CONFIG__MODULE__CRC32
#define WUFFS_CONFIG__MODULE__DEFLATE
#define WUFFS_CONFIG__MODULE__JPEG
#define WUFFS_CONFIG__MODULE__PNG
#define WUFFS_CONFIG__MODULE__TARGA
#define WUFFS_CONFIG__MODULE__ZLIB
#define WUFFS_CONFIG__DST_PIXEL_FORMAT__ENABLE_ALLOWLIST
#define WUFFS_CONFIG__DST_PIXEL_FORMAT__ALLOW_Y
#define WUFFS_CONFIG__DST_PIXEL_FORMAT__ALLOW_BGR
#define WUFFS_CONFIG__DST_PIXEL_FORMAT__ALLOW_BGRA_NONPREMUL
#define WUFFS_CONFIG__DST_PIXEL_FORMAT__ALLOW_BGRA_PREMUL
#define WUFFS_CONFIG__DST_PIXEL_FORMAT__ALLOW_RGB
#define WUFFS_CONFIG__DST_PIXEL_FORMAT__ALLOW_RGBA_NONPREMUL
#define WUFFS_CONFIG__DST_PIXEL_FORMAT__ALLOW_RGBA_PREMUL
#include <wuffs-unsupported-snapshot.c>

namespace {

enum class DecoderKind {
    Bmp,
    Jpeg,
    Png,
    Targa
};

struct DecoderSlot {
    void* decoder = nullptr;
};

std::FILE* openForReading(const std::filesystem::path& path)
{
#ifdef _WIN32
    // The wide-character name keeps characters such as å, ä and ö whatever the code page.
    return _wfopen(path.c_str(), L"rb");
#else
    return std::fopen(path.c_str(), "rb");
#endif
}

bool readFile(const std::filesystem::path& path, std::vector<unsigned char>& bytes, std::string* errorMessage)
{
    // Use C stdio (fopen/fseek/fread) instead of std::ifstream: single-pass
    // read with less C++ iostream overhead and no double seeking. Faster for
    // the per-frame blocking reads done by the image decode workers.
    std::FILE* file = openForReading(path);
    if (!file) {
        if (errorMessage) {
            *errorMessage = "Could not open image file '" + CSlice::pathToUtf8(path) + "'";
        }
        return false;
    }

    if (std::fseek(file, 0, SEEK_END) != 0) {
        std::fclose(file);
        if (errorMessage) {
            *errorMessage = "Could not seek image file '" + CSlice::pathToUtf8(path) + "'";
        }
        return false;
    }
    const long size = std::ftell(file);
    if (size <= 0) {
        std::fclose(file);
        if (errorMessage) {
            *errorMessage = "Image file is empty: '" + CSlice::pathToUtf8(path) + "'";
        }
        return false;
    }
    else if (size > static_cast<long>(std::numeric_limits<int>::max())) {
        std::fclose(file);
        if (errorMessage) {
            *errorMessage = "Image file is too large for Wuffs STB-compatible loading: '" + CSlice::pathToUtf8(path) + "'";
        }
        return false;
    }

    bytes.resize(static_cast<std::size_t>(size));
    if (std::fseek(file, 0, SEEK_SET) != 0) {
        std::fclose(file);
        if (errorMessage) {
            *errorMessage = "Could not seek image file '" + CSlice::pathToUtf8(path) + "'";
        }
        return false;
    }
    const std::size_t readCount = std::fread(bytes.data(), 1, static_cast<std::size_t>(size), file);
    std::fclose(file);
    if (readCount != static_cast<std::size_t>(size)) {
        if (errorMessage) {
            *errorMessage = "Could not read image file '" + CSlice::pathToUtf8(path) + "'";
        }
        return false;
    }
    return true;
}

bool decoderKind(wuffs_base__slice_u8 bytes, DecoderKind& kind)
{
    const int32_t fourcc = wuffs_base__magic_number_guess_fourcc(bytes, true);
    switch (fourcc) {
        case WUFFS_BASE__FOURCC__BMP:
            kind = DecoderKind::Bmp;
            return true;
        case WUFFS_BASE__FOURCC__JPEG:
            kind = DecoderKind::Jpeg;
            return true;
        case WUFFS_BASE__FOURCC__PNG:
            kind = DecoderKind::Png;
            return true;
        case WUFFS_BASE__FOURCC__TGA:
            kind = DecoderKind::Targa;
            return true;
        default:
            return false;
    }
}

void freeDecoder(DecoderSlot& slot)
{
    std::free(slot.decoder);
    slot.decoder = nullptr;
}

template <typename Decoder, typename Alloc, typename Initialize>
wuffs_base__image_decoder* resetDecoder(DecoderSlot& slot, Alloc alloc, Initialize initialize)
{
    if (!slot.decoder) {
        slot.decoder = alloc();
        return reinterpret_cast<wuffs_base__image_decoder*>(slot.decoder);
    }

    Decoder* decoder = static_cast<Decoder*>(slot.decoder);
    const wuffs_base__status status = initialize(decoder, sizeof(Decoder), WUFFS_VERSION, WUFFS_INITIALIZE__DEFAULT_OPTIONS);
    if (status.repr) {
        freeDecoder(slot);
        slot.decoder = alloc();
    }
    return reinterpret_cast<wuffs_base__image_decoder*>(slot.decoder);
}

struct PixelFormatChoice {
    uint32_t wuffsFormat = WUFFS_BASE__PIXEL_FORMAT__RGB;
    CSlice::Wuffs::Image::PixelDataFormat imageFormat = CSlice::Wuffs::Image::PixelDataFormat::Rgb8;
};

PixelFormatChoice choosePixelFormat(wuffs_base__pixel_format sourceFormat)
{
    switch (sourceFormat.repr) {
        case WUFFS_BASE__PIXEL_FORMAT__Y:
            return { WUFFS_BASE__PIXEL_FORMAT__Y, CSlice::Wuffs::Image::PixelDataFormat::Gray8 };
        case WUFFS_BASE__PIXEL_FORMAT__BGR:
            return { WUFFS_BASE__PIXEL_FORMAT__BGR, CSlice::Wuffs::Image::PixelDataFormat::Bgr8 };
        case WUFFS_BASE__PIXEL_FORMAT__RGB:
            return { WUFFS_BASE__PIXEL_FORMAT__RGB, CSlice::Wuffs::Image::PixelDataFormat::Rgb8 };
        case WUFFS_BASE__PIXEL_FORMAT__BGRA_NONPREMUL:
        case WUFFS_BASE__PIXEL_FORMAT__BGRA_PREMUL:
        case WUFFS_BASE__PIXEL_FORMAT__BGRA_BINARY:
            return { sourceFormat.repr == WUFFS_BASE__PIXEL_FORMAT__BGRA_PREMUL
                    ? WUFFS_BASE__PIXEL_FORMAT__BGRA_PREMUL
                    : WUFFS_BASE__PIXEL_FORMAT__BGRA_NONPREMUL,
                CSlice::Wuffs::Image::PixelDataFormat::Bgra8 };
        case WUFFS_BASE__PIXEL_FORMAT__RGBA_NONPREMUL:
        case WUFFS_BASE__PIXEL_FORMAT__RGBA_PREMUL:
        case WUFFS_BASE__PIXEL_FORMAT__RGBA_BINARY:
            return { sourceFormat.repr == WUFFS_BASE__PIXEL_FORMAT__RGBA_PREMUL
                    ? WUFFS_BASE__PIXEL_FORMAT__RGBA_PREMUL
                    : WUFFS_BASE__PIXEL_FORMAT__RGBA_NONPREMUL,
                CSlice::Wuffs::Image::PixelDataFormat::Rgba8 };
        default:
            break;
    }

    const bool hasAlpha = wuffs_base__pixel_format__transparency(&sourceFormat) != WUFFS_BASE__PIXEL_ALPHA_TRANSPARENCY__OPAQUE;
    return hasAlpha
        ? PixelFormatChoice{ WUFFS_BASE__PIXEL_FORMAT__BGRA_NONPREMUL, CSlice::Wuffs::Image::PixelDataFormat::Bgra8 }
        : PixelFormatChoice{ WUFFS_BASE__PIXEL_FORMAT__BGR, CSlice::Wuffs::Image::PixelDataFormat::Bgr8 };
}

std::uint32_t readBigEndian32(const unsigned char* bytes)
{
    return (static_cast<std::uint32_t>(bytes[0]) << 24) | (static_cast<std::uint32_t>(bytes[1]) << 16) |
        (static_cast<std::uint32_t>(bytes[2]) << 8) | static_cast<std::uint32_t>(bytes[3]);
}

// Compares the checksums of the chunks that a PNG image is made of. A chunk that is cut off is left to
// the decoder. Other kinds of files have no checksums.
bool pngChecksumsMatch(const std::vector<unsigned char>& file)
{
    static constexpr unsigned char signature[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
    if (file.size() < sizeof(signature) || std::memcmp(file.data(), signature, sizeof(signature)) != 0) {
        return true;
    }
    for (std::size_t at = sizeof(signature); at + 12u <= file.size();) {
        const std::size_t chunkBytes = readBigEndian32(file.data() + at);
        const unsigned char* type = file.data() + at + 4u;
        if (chunkBytes > file.size() - at - 12u) {
            return true;
        }
        // The names of the chunks that only hold additional information start with a small letter.
        if ((type[0] & 0x20) == 0) {
            wuffs_crc32__ieee_hasher hasher;
            if (wuffs_crc32__ieee_hasher__initialize(&hasher, sizeof(hasher), WUFFS_VERSION, 0).repr) {
                return true;
            }
            const std::uint32_t checksum = wuffs_crc32__ieee_hasher__update_u32(&hasher,
                wuffs_base__make_slice_u8(const_cast<unsigned char*>(type), chunkBytes + 4u));
            if (checksum != readBigEndian32(type + 4u + chunkBytes)) {
                return false;
            }
        }
        if (std::memcmp(type, "IEND", 4) == 0) {
            return true;
        }
        at += 12u + chunkBytes;
    }
    return true;
}

// Copies without reading the destination into the CPU cache first, which saves memory
// bandwidth when the data is not used by the CPU again.
void copyPastCache(unsigned char* destination, const unsigned char* source, std::size_t bytes)
{
#if defined(__AVX2__)
    const std::size_t misaligned = reinterpret_cast<std::uintptr_t>(destination) & 31u;
    const std::size_t head = std::min(bytes, (32u - misaligned) & 31u);
    std::memcpy(destination, source, head);
    destination += head;
    source += head;
    bytes -= head;
    for (; bytes >= 32; bytes -= 32, destination += 32, source += 32) {
        _mm256_stream_si256(reinterpret_cast<__m256i*>(destination), _mm256_loadu_si256(reinterpret_cast<const __m256i*>(source)));
    }
#endif
    std::memcpy(destination, source, bytes);
}

// Decodes the common kind of PNG (8-bit RGB or RGBA, not interlaced) a few rows at a time.
//
// Wuffs' own frame decoder inflates the whole image into memory before it undoes the row
// filters. For an 8K image that is 200 MB written and read again per frame, and with several
// images at once the memory bandwidth, not the CPU, limits the speed. Here the inflated data
// stays in the CPU cache, and only the finished rows are written to memory.
class PngRowDecoder {
public:
    PngRowDecoder() = default;
    PngRowDecoder(const PngRowDecoder&) = delete;
    PngRowDecoder& operator=(const PngRowDecoder&) = delete;
    ~PngRowDecoder()
    {
        std::free(m_zlib);
        std::free(m_filters);
    }

    // The size and channel count when the file is of the kind this class decodes.
    static bool supports(const std::vector<unsigned char>& file, std::uint32_t& width, std::uint32_t& height, std::uint32_t& channels)
    {
        static constexpr unsigned char signature[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
        if (file.size() < firstChunk || std::memcmp(file.data(), signature, sizeof(signature)) != 0 ||
            std::memcmp(file.data() + 12, "IHDR", 4) != 0) {
            return false;
        }
        width = readBigEndian32(file.data() + 16);
        height = readBigEndian32(file.data() + 20);
        const int bitDepth = file[24];
        const int colorType = file[25];
        const int interlace = file[28];
        channels = colorType == 2 ? 3 : 4;
        if (bitDepth != 8 || (colorType != 2 && colorType != 6) || interlace != 0 || width == 0 || height == 0 ||
            width > 0xFFFFFFu || height > 0xFFFFFFu) {
            return false;
        }
        // Transparent colours and animations are left to the general decoder.
        for (std::size_t at = firstChunk; at + 12 <= file.size();) {
            const unsigned char* type = file.data() + at + 4;
            if (std::memcmp(type, "IDAT", 4) == 0) {
                return true;
            }
            if (std::memcmp(type, "tRNS", 4) == 0 || std::memcmp(type, "acTL", 4) == 0) {
                return false;
            }
            at += 12 + static_cast<std::size_t>(readBigEndian32(file.data() + at));
        }
        return false;
    }

    // Writes width * height * channels bytes. Returns false when the data is damaged; the caller
    // then runs the general decoder, which describes the error.
    bool decode(const std::vector<unsigned char>& file, std::uint32_t width, std::uint32_t height, std::uint32_t channels, unsigned char* destination)
    {
        if (!m_zlib) {
            m_zlib = wuffs_zlib__decoder__alloc();
        }
        if (!m_filters) {
            m_filters = wuffs_png__decoder__alloc();
        }
        if (!m_zlib || !m_filters ||
            wuffs_zlib__decoder__initialize(m_zlib, sizeof(*m_zlib), WUFFS_VERSION, WUFFS_INITIALIZE__LEAVE_INTERNAL_BUFFERS_UNINITIALIZED).repr) {
            return false;
        }
        wuffs_zlib__decoder__set_quirk(m_zlib, WUFFS_BASE__QUIRK_IGNORE_CHECKSUM, 1);

        const std::size_t rowBytes = static_cast<std::size_t>(width) * channels;
        const std::size_t windowBytes = std::max<std::size_t>(512u * 1024u, 4u * (rowBytes + 1u) + historyBytes);
        m_window.resize(windowBytes);
        for (std::vector<unsigned char>& row : m_rows) {
            // The filters read a few bytes past the pixel they work on.
            row.resize(rowBytes + 16u);
        }

        // The inflater refers back to its last 32 KB of output, so those stay in the window
        // unchanged and the row filters are undone in separate row buffers.
        wuffs_base__io_buffer inflated = wuffs_base__slice_u8__writer(wuffs_base__make_slice_u8(m_window.data(), windowBytes));
        unsigned char workBuffer[1] = { 0 };
        const unsigned char* previousRow = nullptr;
        std::size_t rowIndex = 0;
        std::size_t next = firstChunk;
        const unsigned char* data = nullptr;
        std::size_t dataBytes = 0;
        std::uint32_t y = 0;
        while (true) {
            while (dataBytes == 0) {
                if (next + 12u > file.size()) {
                    return false;
                }
                const std::size_t chunkBytes = readBigEndian32(file.data() + next);
                const unsigned char* type = file.data() + next + 4u;
                if (chunkBytes > file.size() - next - 12u || std::memcmp(type, "IEND", 4) == 0) {
                    return false;
                }
                if (std::memcmp(type, "IDAT", 4) == 0) {
                    data = type + 4;
                    dataBytes = chunkBytes;
                }
                next += 12u + chunkBytes;
            }

            wuffs_base__io_buffer source = wuffs_base__ptr_u8__reader(const_cast<unsigned char*>(data), dataBytes, false);
            const wuffs_base__status status = wuffs_zlib__decoder__transform_io(m_zlib, &inflated, &source, wuffs_base__make_slice_u8(workBuffer, 1));
            data += source.meta.ri;
            dataBytes -= source.meta.ri;
            const bool finished = status.repr == nullptr;
            const bool windowFull = status.repr == wuffs_base__suspension__short_write;
            const bool needsData = status.repr == wuffs_base__suspension__short_read && dataBytes == 0;
            if (!finished && !windowFull && !needsData) {
                return false;
            }

            while (y < height && inflated.meta.wi - inflated.meta.ri > rowBytes) {
                const unsigned char* filtered = m_window.data() + inflated.meta.ri;
                unsigned char* row = m_rows[rowIndex].data();
                std::memcpy(row, filtered + 1, rowBytes);
                if (!undoFilter(filtered[0], row, previousRow, rowBytes, channels)) {
                    return false;
                }
                copyPastCache(destination + y * rowBytes, row, rowBytes);
                previousRow = row;
                rowIndex = 1u - rowIndex;
                inflated.meta.ri += rowBytes + 1u;
                ++y;
            }
            if (finished) {
#if defined(__AVX2__)
                _mm_sfence();
#endif
                return y == height && inflated.meta.wi == inflated.meta.ri;
            }
            if (windowFull && wuffs_base__io_buffer__compact_retaining(&inflated, historyBytes) == 0) {
                return false; // more data than the image has rows
            }
        }
    }

private:
    static constexpr std::size_t firstChunk = 33;
    static constexpr std::size_t historyBytes = 32768;

    bool undoFilter(int filter, unsigned char* row, const unsigned char* previousRow, std::size_t bytes, std::uint32_t channels)
    {
        const wuffs_base__slice_u8 current = wuffs_base__make_slice_u8(row, bytes);
        // The row above the first one counts as zeros, which Wuffs' filters expect as an empty slice.
        const wuffs_base__slice_u8 previous = wuffs_base__make_slice_u8(const_cast<unsigned char*>(previousRow), previousRow ? bytes : 0u);
        if (filter == 4 && !previousRow) {
            // Without a row above, Paeth is the same as Sub. Wuffs' Paeth functions leave this
            // case to their caller.
            filter = 1;
        }
#if defined(WUFFS_PRIVATE_IMPL__CPU_ARCH__X86_64_V2)
        const bool sse = wuffs_base__cpu_arch__have_x86_sse42();
#endif
        switch (filter) {
        case 0:
            return true;
        case 1:
#if defined(WUFFS_PRIVATE_IMPL__CPU_ARCH__X86_64_V2)
            if (sse && channels == 4) {
                wuffs_png__decoder__filter_1_distance_4_x86_sse42(m_filters, current);
                return true;
            }
#endif
            channels == 3 ? wuffs_png__decoder__filter_1_distance_3_fallback(m_filters, current)
                          : wuffs_png__decoder__filter_1_distance_4_fallback(m_filters, current);
            return true;
        case 2:
            wuffs_png__decoder__filter_2(m_filters, current, previous);
            return true;
        case 3:
#if defined(WUFFS_PRIVATE_IMPL__CPU_ARCH__X86_64_V2)
            if (sse && channels == 4) {
                wuffs_png__decoder__filter_3_distance_4_x86_sse42(m_filters, current, previous);
                return true;
            }
#endif
            channels == 3 ? wuffs_png__decoder__filter_3_distance_3_fallback(m_filters, current, previous)
                          : wuffs_png__decoder__filter_3_distance_4_fallback(m_filters, current, previous);
            return true;
        case 4:
#if defined(WUFFS_PRIVATE_IMPL__CPU_ARCH__X86_64_V2)
            if (sse) {
                channels == 3 ? wuffs_png__decoder__filter_4_distance_3_x86_sse42(m_filters, current, previous)
                              : wuffs_png__decoder__filter_4_distance_4_x86_sse42(m_filters, current, previous);
                return true;
            }
#endif
            channels == 3 ? wuffs_png__decoder__filter_4_distance_3_fallback(m_filters, current, previous)
                          : wuffs_png__decoder__filter_4_distance_4_fallback(m_filters, current, previous);
            return true;
        default:
            return false;
        }
    }

    wuffs_zlib__decoder* m_zlib = nullptr;
    wuffs_png__decoder* m_filters = nullptr; // only passed to the filter functions
    std::vector<unsigned char> m_window;
    std::vector<unsigned char> m_rows[2];
};

std::string statusMessage(const char* fallback, const wuffs_base__status& status, const std::filesystem::path& path)
{
    std::string message = fallback;
    if (status.repr) {
        message += ": ";
        message += status.repr;
    }
    message += " '" + CSlice::pathToUtf8(path) + "'";
    return message;
}

} // namespace

namespace CSlice::Wuffs {

struct DecodeContext::Impl {
    std::vector<unsigned char> encodedBytes;
    std::vector<unsigned char> workBuffer;
    PngRowDecoder pngRows;
    DecoderSlot bmp;
    DecoderSlot jpeg;
    DecoderSlot png;
    DecoderSlot targa;

    ~Impl()
    {
        freeDecoder(bmp);
        freeDecoder(jpeg);
        freeDecoder(png);
        freeDecoder(targa);
    }

    wuffs_base__image_decoder* decoder(DecoderKind kind)
    {
        switch (kind) {
            case DecoderKind::Bmp:
                return resetDecoder<wuffs_bmp__decoder>(bmp, wuffs_bmp__decoder__alloc, wuffs_bmp__decoder__initialize);
            case DecoderKind::Jpeg:
                return resetDecoder<wuffs_jpeg__decoder>(jpeg, wuffs_jpeg__decoder__alloc, wuffs_jpeg__decoder__initialize);
            case DecoderKind::Png:
                return resetDecoder<wuffs_png__decoder>(png, wuffs_png__decoder__alloc, wuffs_png__decoder__initialize);
            case DecoderKind::Targa:
                return resetDecoder<wuffs_targa__decoder>(targa, wuffs_targa__decoder__alloc, wuffs_targa__decoder__initialize);
        }
        return nullptr;
    }
};

DecodeContext::DecodeContext()
    : m_impl(std::make_unique<Impl>())
{
}

DecodeContext::~DecodeContext() = default;

std::size_t Image::bytesPerPixel() const
{
    switch (format) {
        case PixelDataFormat::Gray8:
            return 1;
        case PixelDataFormat::Rgb8:
        case PixelDataFormat::Bgr8:
            return 3;
        case PixelDataFormat::Rgba8:
        case PixelDataFormat::Bgra8:
            return 4;
    }
    return 0;
}

std::size_t Image::byteSize() const
{
    if (width <= 0 || height <= 0) {
        return 0;
    }
    return static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * bytesPerPixel();
}

bool decodeFile(const std::filesystem::path& path, Image& image, std::string* errorMessage)
{
    DecodeContext context;
    return decodeFile(path, image, context, errorMessage);
}

bool readImageInfo(const std::filesystem::path& path, ImageInfo& info, std::string* errorMessage)
{
    DecodeContext context;
    return readImageInfo(path, info, context, errorMessage);
}

bool readImageInfo(const std::filesystem::path& path, ImageInfo& info, DecodeContext& context, std::string* errorMessage)
{
    std::vector<unsigned char>& bytes = context.m_impl->encodedBytes;
    if (!readFile(path, bytes, errorMessage)) {
        return false;
    }

    wuffs_base__slice_u8 sourceSlice = wuffs_base__make_slice_u8(bytes.data(), bytes.size());
    DecoderKind kind = DecoderKind::Bmp;
    if (!decoderKind(sourceSlice, kind)) {
        if (errorMessage) {
            *errorMessage = "Wuffs could not identify image file '" + CSlice::pathToUtf8(path) + "'";
        }
        return false;
    }

    wuffs_base__image_decoder* decoder = context.m_impl->decoder(kind);
    if (!decoder) {
        if (errorMessage) {
            *errorMessage = "Wuffs could not allocate image decoder '" + CSlice::pathToUtf8(path) + "'";
        }
        return false;
    }

    decoder->set_quirk(WUFFS_BASE__QUIRK_IGNORE_CHECKSUM, 1);
    wuffs_base__io_buffer source = wuffs_base__ptr_u8__reader(bytes.data(), bytes.size(), true);
    wuffs_base__image_config imageConfig = wuffs_base__null_image_config();
    const wuffs_base__status status = decoder->decode_image_config(&imageConfig, &source);
    if (status.repr || !wuffs_base__image_config__is_valid(&imageConfig)) {
        if (errorMessage) {
            *errorMessage = statusMessage("Wuffs could not read image configuration", status, path);
        }
        return false;
    }

    const uint32_t width = wuffs_base__pixel_config__width(&imageConfig.pixcfg);
    const uint32_t height = wuffs_base__pixel_config__height(&imageConfig.pixcfg);
    if (width == 0 || height == 0 || width > static_cast<uint32_t>(std::numeric_limits<int>::max()) || height > static_cast<uint32_t>(std::numeric_limits<int>::max())) {
        if (errorMessage) {
            *errorMessage = "Wuffs image dimensions are invalid or too large '" + CSlice::pathToUtf8(path) + "'";
        }
        return false;
    }

    info.width = static_cast<int>(width);
    info.height = static_cast<int>(height);
    return true;
}

bool decodeFile(const std::filesystem::path& path, Image& image, DecodeContext& context, std::string* errorMessage)
{
    using Clock = std::chrono::steady_clock;
    const auto msSince = [](Clock::time_point start) {
        return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    };
    context.lastTiming = {};
    const Clock::time_point readStart = Clock::now();
    std::vector<unsigned char>& bytes = context.m_impl->encodedBytes;
    const bool readOk = readFile(path, bytes, errorMessage);
    context.lastTiming.readMs = msSince(readStart);
    if (!readOk) {
        return false;
    }
    context.lastTiming.fileBytes = bytes.size();
    const Clock::time_point decodeStart = Clock::now();
    struct DecodeTimer {
        DecodeContext::Timing &timing;
        std::function<double()> elapsed;
        ~DecodeTimer() { timing.decodeMs = elapsed(); }
    } decodeTimer{ context.lastTiming, [&]() { return msSince(decodeStart); } };

    if (context.checkChecksums && !pngChecksumsMatch(bytes)) {
        if (errorMessage) {
            *errorMessage = "PNG file is damaged, its checksum does not match '" + CSlice::pathToUtf8(path) + "'";
        }
        return false;
    }

    // Where an image of the given size goes: the caller's memory, or image.pixels.
    const auto targetFor = [&image](std::size_t imageBytes) {
        image.inDestination = image.destination && image.destinationBytes >= imageBytes;
        if (!image.inDestination) {
            image.pixels.resize(imageBytes);
        }
        return image.inDestination ? image.destination : image.pixels.data();
    };

    std::uint32_t pngWidth = 0;
    std::uint32_t pngHeight = 0;
    std::uint32_t pngChannels = 0;
    if (PngRowDecoder::supports(bytes, pngWidth, pngHeight, pngChannels)) {
        image.width = static_cast<int>(pngWidth);
        image.height = static_cast<int>(pngHeight);
        image.format = pngChannels == 3 ? Image::PixelDataFormat::Rgb8 : Image::PixelDataFormat::Rgba8;
        if (context.m_impl->pngRows.decode(bytes, pngWidth, pngHeight, pngChannels, targetFor(image.byteSize()))) {
            return true;
        }
    }

    wuffs_base__slice_u8 sourceSlice = wuffs_base__make_slice_u8(bytes.data(), bytes.size());
    DecoderKind kind = DecoderKind::Bmp;
    if (!decoderKind(sourceSlice, kind)) {
        if (errorMessage) {
            *errorMessage = "Wuffs could not identify image file '" + CSlice::pathToUtf8(path) + "'";
        }
        return false;
    }

    wuffs_base__image_decoder* decoder = context.m_impl->decoder(kind);
    if (!decoder) {
        if (errorMessage) {
            *errorMessage = "Wuffs could not allocate image decoder '" + CSlice::pathToUtf8(path) + "'";
        }
        return false;
    }

    decoder->set_quirk(WUFFS_BASE__QUIRK_IGNORE_CHECKSUM, 1);
    wuffs_base__io_buffer source = wuffs_base__ptr_u8__reader(bytes.data(), bytes.size(), true);
    wuffs_base__image_config imageConfig = wuffs_base__null_image_config();
    wuffs_base__status status = decoder->decode_image_config(&imageConfig, &source);
    if (status.repr || !wuffs_base__image_config__is_valid(&imageConfig)) {
        if (errorMessage) {
            *errorMessage = statusMessage("Wuffs could not read image configuration", status, path);
        }
        return false;
    }

    const uint32_t width = wuffs_base__pixel_config__width(&imageConfig.pixcfg);
    const uint32_t height = wuffs_base__pixel_config__height(&imageConfig.pixcfg);
    if (width == 0 || height == 0 || width > static_cast<uint32_t>(std::numeric_limits<int>::max()) || height > static_cast<uint32_t>(std::numeric_limits<int>::max())) {
        if (errorMessage) {
            *errorMessage = "Wuffs image dimensions are invalid or too large '" + CSlice::pathToUtf8(path) + "'";
        }
        return false;
    }

    const PixelFormatChoice pixelFormat = choosePixelFormat(wuffs_base__pixel_config__pixel_format(&imageConfig.pixcfg));
    wuffs_base__pixel_config pixelConfig = wuffs_base__null_pixel_config();
    wuffs_base__pixel_config__set(&pixelConfig, pixelFormat.wuffsFormat, WUFFS_BASE__PIXEL_SUBSAMPLING__NONE, width, height);
    const uint64_t pixelBufferLength = wuffs_base__pixel_config__pixbuf_len(&pixelConfig);
    const uint64_t workBufferLength = decoder->workbuf_len().max_incl;
    if (pixelBufferLength == 0 || pixelBufferLength > static_cast<uint64_t>(std::numeric_limits<std::size_t>::max()) ||
        workBufferLength > static_cast<uint64_t>(std::numeric_limits<std::size_t>::max())) {
        if (errorMessage) {
            *errorMessage = "Wuffs image buffer is too large '" + CSlice::pathToUtf8(path) + "'";
        }
        return false;
    }

    image.width = static_cast<int>(width);
    image.height = static_cast<int>(height);
    image.format = pixelFormat.imageFormat;
    unsigned char* const target = targetFor(static_cast<std::size_t>(pixelBufferLength));

    context.m_impl->workBuffer.resize(static_cast<std::size_t>(workBufferLength));
    wuffs_base__pixel_buffer pixelBuffer = wuffs_base__null_pixel_buffer();
    status = wuffs_base__pixel_buffer__set_from_slice(&pixelBuffer,
        &pixelConfig,
        wuffs_base__make_slice_u8(target, static_cast<std::size_t>(pixelBufferLength)));
    if (status.repr) {
        if (errorMessage) {
            *errorMessage = statusMessage("Wuffs could not prepare image buffer", status, path);
        }
        return false;
    }

    status = decoder->decode_frame(&pixelBuffer,
        &source,
        WUFFS_BASE__PIXEL_BLEND__SRC,
        wuffs_base__make_slice_u8(context.m_impl->workBuffer.data(), context.m_impl->workBuffer.size()),
        nullptr);
    if (status.repr) {
        if (errorMessage) {
            *errorMessage = statusMessage("Wuffs could not decode image file", status, path);
        }
        return false;
    }

    return true;
}

bool decodeRgbFile(const std::filesystem::path& path, Image& image, std::string* errorMessage)
{
    return decodeFile(path, image, errorMessage);
}

bool decodeRgbaFile(const std::filesystem::path& path, Image& image, std::string* errorMessage)
{
    return decodeFile(path, image, errorMessage);
}

} // namespace CSlice::Wuffs
