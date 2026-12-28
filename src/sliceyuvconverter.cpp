/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "sliceyuvconverter.h"

#include <algorithm>
#include <cstdio>
#include <iterator>

namespace {

constexpr const char *vertexShader = R"(#version 460 core
void main()
{
    // One triangle that covers the whole viewport
    gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0, 0.0, 1.0);
}
)";

constexpr const char *fragmentShader = R"(#version 460 core
layout(binding = 0) uniform sampler2D image;
layout(location = 0) uniform bool chroma;
layout(location = 1) uniform bool interleaved; // U and V in one plane
layout(location = 2) uniform int bits;
layout(location = 3) uniform int shift; // P010 has its values in the upper 10 of 16 bits
layout(location = 0) out uvec4 plane0;
layout(location = 1) out uvec4 plane1;

// Lines count from the top of the image.
ivec3 pixel(int x, int line)
{
    int height = textureSize(image, 0).y;
    vec3 color = texelFetch(image, ivec2(x, height - 1 - clamp(line, 0, height - 1)), 0).rgb;
    return ivec3(clamp(color, 0.0, 1.0) * 255.0 + 0.5); // windows can have floating-point buffers
}

void main()
{
    ivec2 at = ivec2(gl_FragCoord.xy);
    int largest = (1 << bits) - 1;
    if (!chroma) {
        ivec3 c = pixel(at.x, at.y);
        int y = (8414 * c.r + 16519 * c.g + 3208 * c.b + (32 << 14) + (1 << 8)) >> 9;
        int drop = 14 - bits;
        plane0 = uvec4(clamp((y + (1 << (drop - 1))) >> drop, 0, largest) << shift);
        return;
    }

    // Two pixels wide, and libswscale's bicubic filter vertically
    const int weights[8] = int[8](-58, -172, 492, 1786, 1786, 492, -172, -58);
    int drop = 27 - bits;
    ivec2 sum = ivec2(1 << (drop - 1));
    for (int i = 0; i < 8; ++i) {
        int line = at.y * 2 - 3 + i;
        ivec3 c = pixel(at.x * 2, line) + pixel(at.x * 2 + 1, line);
        ivec2 uv = ivec2(-4865 * c.r - 9528 * c.g + 14392 * c.b, 14392 * c.r - 12061 * c.g - 2332 * c.b);
        sum += weights[i] * (((uv + (256 << 15) + (1 << 9)) >> 10) * 2);
    }
    uvec2 uv = uvec2(clamp(sum >> drop, 0, largest) << shift);
    plane0 = interleaved ? uvec4(uv, 0, 0) : uvec4(uv.x);
    plane1 = uvec4(uv.y);
}
)";

GLuint compile(GLenum type, const char *source)
{
    const GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok != GL_TRUE) {
        char log[1024] = "";
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        std::fprintf(stderr, "Could not compile the video conversion shader: %s\n", log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

GLuint createProgram()
{
    const GLuint vertex = compile(GL_VERTEX_SHADER, vertexShader);
    const GLuint fragment = compile(GL_FRAGMENT_SHADER, fragmentShader);
    GLuint program = 0;
    if (vertex != 0 && fragment != 0) {
        program = glCreateProgram();
        glAttachShader(program, vertex);
        glAttachShader(program, fragment);
        glLinkProgram(program);
        GLint ok = GL_FALSE;
        glGetProgramiv(program, GL_LINK_STATUS, &ok);
        if (ok != GL_TRUE) {
            glDeleteProgram(program);
            program = 0;
        }
    }
    glDeleteShader(vertex);
    glDeleteShader(fragment);
    return program;
}

// Turns a capability off and restores it at the end of the scope.
class Disabled {
public:
    explicit Disabled(GLenum capability)
        : m_capability(capability)
        , m_wasEnabled(glIsEnabled(capability))
    {
        glDisable(capability);
    }
    Disabled(const Disabled &) = delete;
    Disabled &operator=(const Disabled &) = delete;
    ~Disabled()
    {
        if (m_wasEnabled) {
            glEnable(m_capability);
        }
    }

private:
    GLenum m_capability;
    GLboolean m_wasEnabled;
};

struct Format {
    AVPixelFormat pixelFormat;
    int bits;
    int bytes;
    int shift;
    bool interleaved;
};

constexpr Format formats[] = {
    { AV_PIX_FMT_YUV420P, 8, 1, 0, false },
    { AV_PIX_FMT_NV12, 8, 1, 0, true },
    { AV_PIX_FMT_YUV420P10LE, 10, 2, 0, false },
    { AV_PIX_FMT_P010LE, 10, 2, 6, true }
};

const Format *findFormat(AVPixelFormat pixelFormat)
{
    const auto it = std::ranges::find(formats, pixelFormat, &Format::pixelFormat);
    return it == std::end(formats) ? nullptr : it;
}

} // namespace

namespace CSlice {

SliceYuvConverter::~SliceYuvConverter()
{
    cleanup();
}

bool SliceYuvConverter::supports(AVPixelFormat format, glm::ivec2 resolution)
{
    return findFormat(format) && resolution.x > 0 && resolution.y > 0 && resolution.x % 2 == 0 && resolution.y % 2 == 0;
}

bool SliceYuvConverter::initialize(AVPixelFormat pixelFormat, glm::ivec2 resolution)
{
    cleanup();
    if (!supports(pixelFormat, resolution)) {
        return false;
    }
    m_program = createProgram();
    if (m_program == 0) {
        return false;
    }

    const Format &format = *findFormat(pixelFormat);
    glCreateVertexArrays(1, &m_vertexArray);
    glCreateFramebuffers(2, m_framebuffers);
    const glm::ivec2 chromaSize = resolution / 2;
    m_planes.push_back({ 0, resolution, 1, format.bytes, m_framebuffers[0], GL_COLOR_ATTACHMENT0 });
    if (format.interleaved) {
        m_planes.push_back({ 0, chromaSize, 2, format.bytes, m_framebuffers[1], GL_COLOR_ATTACHMENT0 });
    }
    else {
        m_planes.push_back({ 0, chromaSize, 1, format.bytes, m_framebuffers[1], GL_COLOR_ATTACHMENT0 });
        m_planes.push_back({ 0, chromaSize, 1, format.bytes, m_framebuffers[1], GL_COLOR_ATTACHMENT1 });
    }
    const GLenum oneChannel = format.bytes == 2 ? GL_R16UI : GL_R8UI;
    const GLenum twoChannels = format.bytes == 2 ? GL_RG16UI : GL_RG8UI;
    for (Plane &plane : m_planes) {
        glCreateTextures(GL_TEXTURE_2D, 1, &plane.texture);
        glTextureStorage2D(plane.texture, 1, plane.channels == 2 ? twoChannels : oneChannel, plane.size.x, plane.size.y);
        glTextureParameteri(plane.texture, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTextureParameteri(plane.texture, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glNamedFramebufferTexture(plane.framebuffer, plane.attachment, plane.texture, 0);
    }
    constexpr GLenum attachments[2] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
    glNamedFramebufferDrawBuffers(m_framebuffers[0], 1, attachments);
    glNamedFramebufferDrawBuffers(m_framebuffers[1], static_cast<GLsizei>(m_planes.size()) - 1, attachments);
    for (const GLuint framebuffer : m_framebuffers) {
        if (glCheckNamedFramebufferStatus(framebuffer, GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            std::fprintf(stderr, "Could not create the video conversion framebuffers\n");
            cleanup();
            return false;
        }
    }

    glProgramUniform1i(m_program, 1, format.interleaved ? 1 : 0);
    glProgramUniform1i(m_program, 2, format.bits);
    glProgramUniform1i(m_program, 3, format.shift);
    return true;
}

void SliceYuvConverter::convert(GLuint sourceTexture)
{
    GLint previousFramebuffer = 0;
    GLint previousProgram = 0;
    GLint previousVertexArray = 0;
    GLint previousTexture = 0;
    GLint previousViewport[4] = { 0, 0, 0, 0 };
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previousFramebuffer);
    glGetIntegerv(GL_CURRENT_PROGRAM, &previousProgram);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &previousVertexArray);
    glGetIntegeri_v(GL_TEXTURE_BINDING_2D, 0, &previousTexture);
    glGetIntegerv(GL_VIEWPORT, previousViewport);
    {
        const Disabled blend(GL_BLEND);
        const Disabled depthTest(GL_DEPTH_TEST);
        const Disabled scissorTest(GL_SCISSOR_TEST);
        const Disabled cullFace(GL_CULL_FACE);

        glUseProgram(m_program);
        glBindVertexArray(m_vertexArray);
        glBindTextureUnit(0, sourceTexture);
        for (const int chroma : { 0, 1 }) {
            const Plane &plane = m_planes[static_cast<std::size_t>(chroma)];
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, plane.framebuffer);
            glViewport(0, 0, plane.size.x, plane.size.y);
            glProgramUniform1i(m_program, 0, chroma);
            glDrawArrays(GL_TRIANGLES, 0, 3);
        }
    }
    glBindTextureUnit(0, static_cast<GLuint>(previousTexture));
    glBindVertexArray(static_cast<GLuint>(previousVertexArray));
    glUseProgram(static_cast<GLuint>(previousProgram));
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(previousFramebuffer));
    glViewport(previousViewport[0], previousViewport[1], previousViewport[2], previousViewport[3]);
}

void SliceYuvConverter::readBack(GLuint buffer) const
{
    GLint previousFramebuffer = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousFramebuffer);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, buffer);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    std::size_t offset = 0;
    for (const Plane &plane : m_planes) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, plane.framebuffer);
        glReadBuffer(plane.attachment);
        glReadPixels(0, 0, plane.size.x, plane.size.y,
            plane.channels == 2 ? GL_RG_INTEGER : GL_RED_INTEGER,
            plane.bytesPerChannel == 2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_BYTE,
            reinterpret_cast<void *>(offset));
        offset += plane.bytes();
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(previousFramebuffer));
}

void SliceYuvConverter::cleanup()
{
    for (const Plane &plane : m_planes) {
        glDeleteTextures(1, &plane.texture);
    }
    m_planes.clear();
    if (m_framebuffers[0] != 0) {
        glDeleteFramebuffers(2, m_framebuffers);
        m_framebuffers[0] = m_framebuffers[1] = 0;
    }
    if (m_vertexArray != 0) {
        glDeleteVertexArrays(1, &m_vertexArray);
        m_vertexArray = 0;
    }
    if (m_program != 0) {
        glDeleteProgram(m_program);
        m_program = 0;
    }
}

const std::vector<SliceYuvConverter::Plane>& SliceYuvConverter::planes() const
{
    return m_planes;
}

} // namespace CSlice
