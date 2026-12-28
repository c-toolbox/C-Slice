/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sunden
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef CSLICE_SLICEWUFFS_H
#define CSLICE_SLICEWUFFS_H

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace CSlice::Wuffs {

struct ImageInfo {
    int width = 0;
    int height = 0;
};

struct Image {
    enum class PixelDataFormat {
        Gray8,
        Rgb8,
        Bgr8,
        Rgba8,
        Bgra8
    };

    int width = 0;
    int height = 0;
    PixelDataFormat format = PixelDataFormat::Rgb8;
    std::vector<unsigned char> pixels;

    // Memory of the caller, e.g. a mapped GPU buffer, that the image is decoded into instead of
    // `pixels` when it is large enough. The decoder only writes to it.
    unsigned char* destination = nullptr;
    std::size_t destinationBytes = 0;
    // Whether the last decoded image is in `destination`.
    bool inDestination = false;

    std::size_t bytesPerPixel() const;
    std::size_t byteSize() const;
};

class DecodeContext {
public:
    DecodeContext();
    DecodeContext(const DecodeContext&) = delete;
    DecodeContext& operator=(const DecodeContext&) = delete;
    ~DecodeContext();

    // Timing of the most recent decodeFile() call on this context (for diagnostics).
    struct Timing {
        double readMs = 0.0;
        double decodeMs = 0.0;
        std::size_t fileBytes = 0;
    };
    Timing lastTiming;

    // Whether decodeFile() also fails when a checksum shows that a PNG file is damaged. A changed
    // byte does not always stop the decoder, but it changes the image.
    bool checkChecksums = false;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;

    friend bool decodeFile(const std::filesystem::path& path, Image& image, DecodeContext& context, std::string* errorMessage);
    friend bool readImageInfo(const std::filesystem::path& path, ImageInfo& info, DecodeContext& context, std::string* errorMessage);
};

bool decodeFile(const std::filesystem::path& path, Image& image, std::string* errorMessage = nullptr);
bool decodeFile(const std::filesystem::path& path, Image& image, DecodeContext& context, std::string* errorMessage = nullptr);
bool readImageInfo(const std::filesystem::path& path, ImageInfo& info, std::string* errorMessage = nullptr);
bool readImageInfo(const std::filesystem::path& path, ImageInfo& info, DecodeContext& context, std::string* errorMessage = nullptr);
bool decodeRgbFile(const std::filesystem::path& path, Image& image, std::string* errorMessage = nullptr);
bool decodeRgbaFile(const std::filesystem::path& path, Image& image, std::string* errorMessage = nullptr);

} // namespace CSlice::Wuffs

#endif // CSLICE_SLICEWUFFS_H
