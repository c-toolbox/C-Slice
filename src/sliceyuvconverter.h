/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef CSLICE_SLICEYUVCONVERTER_H
#define CSLICE_SLICEYUVCONVERTER_H

extern "C" {
#include <libavutil/pixfmt.h>
}

#include <sgct/glm.h>
#include <sgct/opengl.h>

#include <cstddef>
#include <vector>

namespace CSlice {

// Converts images on the GPU to 4:2:0 video frames, which H.264 and H.265 are encoded from.
//
// The shader repeats the integer arithmetic of libswscale with the settings of SliceEncoder. The
// frames have the same values as when they are converted on the CPU, except for planar 8-bit
// frames: libswscale has a less exact shortcut for those, so values can differ by 1.
//
// The OpenGL context that the converter was initialized in has to be current whenever it is used,
// and when it is destroyed.
class SliceYuvConverter {
public:
    // A plane of the video frame, top row first, in a texture of unsigned integers.
    struct Plane {
        GLuint texture = 0;
        glm::ivec2 size = glm::ivec2{ 0, 0 };
        int channels = 1; // 2 when U and V are interleaved
        int bytesPerChannel = 1;
        GLuint framebuffer = 0;
        GLenum attachment = GL_COLOR_ATTACHMENT0;

        int rowBytes() const { return size.x * channels * bytesPerChannel; }
        std::size_t bytes() const { return static_cast<std::size_t>(rowBytes()) * static_cast<std::size_t>(size.y); }
    };

    SliceYuvConverter() = default;
    SliceYuvConverter(const SliceYuvConverter&) = delete;
    SliceYuvConverter& operator=(const SliceYuvConverter&) = delete;
    ~SliceYuvConverter();

    static bool supports(AVPixelFormat format, glm::ivec2 resolution);

    bool initialize(AVPixelFormat format, glm::ivec2 resolution);
    // The source is a texture with 8 bits per channel, bottom row first.
    void convert(GLuint sourceTexture);
    // Copies the planes, tightly packed and one after the other, to the start of a buffer.
    void readBack(GLuint buffer) const;

    const std::vector<Plane>& planes() const;

private:
    void cleanup();

    std::vector<Plane> m_planes;
    GLuint m_program = 0;
    GLuint m_vertexArray = 0;
    GLuint m_framebuffers[2] = { 0, 0 }; // luma, chroma
};

} // namespace CSlice

#endif // CSLICE_SLICEYUVCONVERTER_H
