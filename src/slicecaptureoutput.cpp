/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "slicecaptureoutput.h"

#include "utils/pathstrings.h"

#include <sgct/config.h>
#include <sgct/window.h>

#include <QThreadPool>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <numeric>
#include <thread>

namespace CSlice {

SliceCaptureOutput::SliceCaptureOutput() = default;

SliceCaptureOutput::~SliceCaptureOutput()
{
    cleanup();
}

void SliceCaptureOutput::configure(std::filesystem::path output, GLenum pixelFormat, int bytesPerPixel, int captureSlotCount, WorkSignal* slotFreed)
{
    cleanup();
    m_output = std::move(output);
    m_pixelFormat = pixelFormat;
    m_bytesPerPixel = bytesPerPixel;
    m_captureSlotCount = std::max(1, captureSlotCount);
    m_slotFreed = slotFreed;
    m_active = true;
}

bool SliceCaptureOutput::initializeMovie(const sgct::Window& window, const EncoderOptions& options)
{
    const glm::ivec2 resolution = window.framebufferResolution();
    if (resolution.x <= 0 || resolution.y <= 0) {
        m_active = false;
        return false;
    }

    m_resolution = resolution;
    sgct::Window::makeSharedContextCurrent();
    if (!openEncoder(options, options.cudaDevice) && !(options.cudaDevice && openEncoder(options, nullptr))) {
        m_active = false;
        return false;
    }
    chooseRoute();
    return true;
}

void SliceCaptureOutput::initializeStillImages(StillImageOptions options)
{
    m_stillImages = std::make_unique<StillImages>();
    m_stillImages->options = std::move(options);
}

bool SliceCaptureOutput::openEncoder(const EncoderOptions& options, AVBufferRef* cudaDevice)
{
    m_encoder = std::make_unique<SliceEncoder>();
    m_encoder->setUseOnlyIframes(options.useOnlyIframes);
    m_encoder->setGopSize(options.gopSize);
    m_encoder->setDesiredCodec(options.codec);
    m_encoder->setHardwareEncoderName(options.hardwareEncoderName);
    m_encoder->setFrameRate(options.frameRateNum, options.frameRateDen);
    m_encoder->setInputFrameRate(options.inputFrameRateNum, options.inputFrameRateDen);
    m_encoder->setConstantQuality(options.constantQuality);
    m_encoder->setPreset(options.preset);
    m_encoder->setLibxTune(options.libxTune);
    m_encoder->setNvencTune(options.nvencTune);
    m_encoder->setNvencHardwareFrames(options.nvencHardwareFrames);
    m_encoder->setNvencDevice(cudaDevice);
    m_encoder->setNvencSplitPictures(options.nvencSplitPictures);
    m_encoder->setEncodingBitDepth(options.encodingBitDepth);
    m_encoder->setCodecProfile(options.codecProfile);
    m_encoder->setTileWidth(options.tileWidth);
    m_encoder->setMaxBitrateMBps(options.maxBitrateMBps);
    m_encoder->setParameterFile(options.parameterFile);
    m_encoder->setContainerMetadata(options.containerMetadata);
    m_encoder->setInputPixelFormat(AV_PIX_FMT_BGR24);
    if (!m_encoder->init(m_output, m_resolution.x, m_resolution.y, options.maxEncoderThreads)) {
        m_encoder.reset();
        return false;
    }
    return true;
}

// Takes the fastest way that works for this encoder.
void SliceCaptureOutput::chooseRoute()
{
    m_route = Route::Pixels;
    if (!m_encoder->acceptsConvertedFrames()) {
        return;
    }
    m_converter = std::make_unique<SliceYuvConverter>();
    if (!m_converter->initialize(m_encoder->encoderPixelFormat(), m_resolution)) {
        m_converter.reset();
        return;
    }
    m_route = Route::Planes;

    if (!m_encoder->usingNvencHardwareFrames()) {
        return;
    }
    m_cudaTransfer = std::make_unique<SliceCudaTransfer>();
    if (m_cudaTransfer->initialize(m_encoder->hardwareFrames(), m_converter->planes(), m_captureSlotCount)) {
        m_route = Route::Cuda;
    }
    else {
        m_cudaTransfer.reset();
    }
}

bool SliceCaptureOutput::startReadback(sgct::Window& window, int sequenceIndex, int frameNumber)
{
    const GLuint sourceTexture = window.frameBufferTextureEye(sgct::Eye::MonoOrLeft);
    const glm::ivec2 resolution = window.framebufferResolution();
    if (sourceTexture == 0 || resolution.x <= 0 || resolution.y <= 0) {
        return false;
    }
    // An encoder can not change its size.
    if (m_encoder && resolution != m_resolution) {
        return false;
    }
    m_resolution = resolution;

    // SGCT draws to the window's texture in this context, so no synchronization is needed.
    sgct::Window::makeSharedContextCurrent();
    while (m_readbackSlots.size() < static_cast<std::size_t>(m_captureSlotCount)) {
        m_readbackSlots.push_back(std::make_unique<ReadbackSlot>());
        m_readbackSlots.back()->index = static_cast<int>(m_readbackSlots.size()) - 1;
    }
    ReadbackSlot* slot = freeReadbackSlot();
    if (!slot) {
        return false;
    }

    if (m_route != Route::Pixels) {
        m_converter->convert(sourceTexture);
    }
    if (m_route == Route::Cuda) {
        slot->cudaFrame = m_cudaTransfer->start(slot->index);
        if (!slot->cudaFrame) {
            return false;
        }
    }
    else {
        if (!ensureReadbackSlotPbo(*slot)) {
            return false;
        }
        if (m_route == Route::Planes) {
            m_converter->readBack(slot->pbo);
        }
        else {
            readBackPixels(*slot, sourceTexture);
        }
        slot->fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    }
    glFlush();
    slot->sequenceIndex = sequenceIndex;
    slot->frameNumber = frameNumber;
    slot->resolution = resolution;
    slot->state = ReadbackSlot::State::Reading;
    return true;
}

void SliceCaptureOutput::readBackPixels(ReadbackSlot& slot, GLuint sourceTexture)
{
    GLint previousReadFramebuffer = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousReadFramebuffer);
    if (slot.framebuffer == 0) {
        glGenFramebuffers(1, &slot.framebuffer);
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, slot.framebuffer);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, sourceTexture, 0);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, slot.pbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, m_resolution.x, m_resolution.y, m_pixelFormat, GL_UNSIGNED_BYTE, nullptr);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(previousReadFramebuffer));
}

SliceCudaTransfer::Progress SliceCaptureOutput::readbackProgress(const ReadbackSlot& slot) const
{
    if (m_route == Route::Cuda) {
        return m_cudaTransfer->progress(slot.index);
    }
    switch (glClientWaitSync(slot.fence, 0, 0)) {
    case GL_ALREADY_SIGNALED:
    case GL_CONDITION_SATISFIED:
        return SliceCudaTransfer::Progress::Finished;
    case GL_TIMEOUT_EXPIRED:
        return SliceCudaTransfer::Progress::Copying;
    default:
        return SliceCudaTransfer::Progress::Failed;
    }
}

bool SliceCaptureOutput::pump(bool block)
{
    // The GPU needs a fraction of a second for the few frames there can be, unless it hangs.
    constexpr auto maxWait = std::chrono::seconds(30);
    const auto giveUpAt = std::chrono::steady_clock::now() + maxWait;
    while (m_active) {
        const auto it = std::ranges::find_if(m_readbackSlots, [this](const std::unique_ptr<ReadbackSlot>& slot) {
            return slot->state == ReadbackSlot::State::Reading && slot->sequenceIndex == m_readBackFrames;
        });
        if (it == m_readbackSlots.end()) {
            break;
        }

        ReadbackSlot& slot = **it;
        const SliceCudaTransfer::Progress progress = readbackProgress(slot);
        if (progress == SliceCudaTransfer::Progress::Copying && !block) {
            break;
        }
        if (progress == SliceCudaTransfer::Progress::Copying && std::chrono::steady_clock::now() < giveUpAt) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }
        if (progress != SliceCudaTransfer::Progress::Finished) {
            std::fprintf(stderr, "Could not read frame %d back from the GPU\n", slot.sequenceIndex);
            return false;
        }

        FramePtr frame;
        if (m_route == Route::Cuda) {
            frame = std::move(slot.cudaFrame);
        }
        else {
            glDeleteSync(slot.fence);
            slot.fence = nullptr;
            if (m_encoder) {
                const AVPixelFormat format = m_route == Route::Planes ? m_encoder->encoderPixelFormat() : AV_PIX_FMT_BGR24;
                frame = SliceEncoder::wrapPixels(format, m_resolution.x, m_resolution.y, slot.pixels);
            }
        }
        ++m_readBackFrames;

        if (!hasEncoder()) {
            slot.state = ReadbackSlot::State::Free;
            continue;
        }
        slot.state = ReadbackSlot::State::Encoding;
        const auto released = [&slot, slotFreed = m_slotFreed]() {
            slot.state = ReadbackSlot::State::Free;
            if (slotFreed) {
                slotFreed->notify();
            }
        };
        if (m_stillImages) {
            queueStillImage(slot, released);
        }
        else if (!m_encoder->queueFrame(std::move(frame), released)) {
            return false;
        }
    }
    return ok();
}

void SliceCaptureOutput::queueStillImage(const ReadbackSlot& slot, std::function<void()> released)
{
    QThreadPool::globalInstance()->start([images = m_stillImages.get(), path = numberedOutputPath(m_output, slot.frameNumber),
                                          resolution = slot.resolution, pixels = slot.pixels, released = std::move(released)]() {
        const StillImageOptions& options = images->options;
        if (images->failed) {
            released();
        }
        else if (SliceEncoder::encodeStill(path, options.codec, resolution.x, resolution.y, pixels, released, options.quality, options.parameterFile)) {
            ++images->written;
        }
        else {
            images->failed = true;
            std::fprintf(stderr, "Failed to write image output '%s'\n", pathToUtf8(path).c_str());
        }
    });
}

bool SliceCaptureOutput::finish()
{
    if (m_stillImages) {
        QThreadPool::globalInstance()->waitForDone();
    }
    else if (m_encoder) {
        m_encoder->drain();
    }
    return ok();
}

void SliceCaptureOutput::cleanup()
{
    // The slots are still being read until all encoding has ended.
    finish();
    m_encoder.reset();
    m_stillImages.reset();
    m_cudaTransfer.reset();
    m_converter.reset();
    m_route = Route::Pixels;
    for (const std::unique_ptr<ReadbackSlot>& slot : m_readbackSlots) {
        destroyReadbackSlot(*slot);
    }
    m_readbackSlots.clear();
    m_readBackFrames = 0;
    m_active = false;
}

bool SliceCaptureOutput::active() const
{
    return m_active;
}

void SliceCaptureOutput::setActive(bool active)
{
    m_active = active;
}

bool SliceCaptureOutput::hasEncoder() const
{
    return m_encoder || m_stillImages;
}

bool SliceCaptureOutput::ok() const
{
    return m_stillImages ? !m_stillImages->failed : !m_encoder || m_encoder->isOk();
}

bool SliceCaptureOutput::usingCudaInterop() const
{
    return m_route == Route::Cuda;
}

bool SliceCaptureOutput::usingNvencHardwareFrames() const
{
    return m_encoder && m_encoder->usingNvencHardwareFrames();
}

bool SliceCaptureOutput::nvencHardwareFramesRequested() const
{
    return m_encoder && m_encoder->nvencHardwareFramesRequestedByUser();
}

bool SliceCaptureOutput::readbackQueueFull() const
{
    return m_readbackSlots.size() >= static_cast<std::size_t>(m_captureSlotCount) && !freeReadbackSlot();
}

int SliceCaptureOutput::readBackFrameCount() const
{
    return m_readBackFrames;
}

int SliceCaptureOutput::encodedFrameCount() const
{
    if (m_stillImages) {
        return m_stillImages->written;
    }
    return m_encoder ? m_encoder->processedFrameCount() : m_readBackFrames;
}

const std::filesystem::path& SliceCaptureOutput::outputPath() const
{
    return m_output;
}

SliceCaptureOutput::ReadbackSlot* SliceCaptureOutput::freeReadbackSlot() const
{
    const auto it = std::ranges::find_if(m_readbackSlots, [](const std::unique_ptr<ReadbackSlot>& slot) {
        return slot->state == ReadbackSlot::State::Free;
    });
    return it == m_readbackSlots.end() ? nullptr : it->get();
}

std::size_t SliceCaptureOutput::readbackBytes() const
{
    if (m_route == Route::Planes) {
        return std::accumulate(m_converter->planes().begin(), m_converter->planes().end(), std::size_t{ 0 },
            [](std::size_t sum, const SliceYuvConverter::Plane& plane) { return sum + plane.bytes(); });
    }
    return static_cast<std::size_t>(m_resolution.x) * static_cast<std::size_t>(m_resolution.y) * static_cast<std::size_t>(m_bytesPerPixel);
}

bool SliceCaptureOutput::ensureReadbackSlotPbo(ReadbackSlot& slot)
{
    // FFmpeg converts blocks of 16 pixels, so it can read beyond the end of the last row. Without
    // room for that it crashes when the picture ends close to the end of a memory page.
    constexpr std::size_t padding = 128;
    const std::size_t bytes = readbackBytes() + padding;
    if (slot.pixels && slot.bytes == bytes) {
        return true;
    }

    destroyReadbackSlot(slot);
    // Client storage puts the buffer in memory that the CPU reads at full speed.
    constexpr GLbitfield access = GL_MAP_READ_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    glGenBuffers(1, &slot.pbo);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, slot.pbo);
    glBufferStorage(GL_PIXEL_PACK_BUFFER, static_cast<GLsizeiptr>(bytes), nullptr, access | GL_CLIENT_STORAGE_BIT);
    slot.pixels = static_cast<const unsigned char*>(glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, static_cast<GLsizeiptr>(bytes), access));
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    slot.bytes = bytes;
    return slot.pixels != nullptr;
}

void SliceCaptureOutput::destroyReadbackSlot(ReadbackSlot& slot)
{
    if (slot.fence) {
        glDeleteSync(slot.fence);
        slot.fence = nullptr;
    }
    if (slot.pbo != 0) {
        glDeleteBuffers(1, &slot.pbo); // also unmaps it
        slot.pbo = 0;
    }
    if (slot.framebuffer != 0) {
        glDeleteFramebuffers(1, &slot.framebuffer);
        slot.framebuffer = 0;
    }
    slot.cudaFrame.reset();
    slot.pixels = nullptr;
    slot.bytes = 0;
    slot.sequenceIndex = -1;
    slot.state = ReadbackSlot::State::Free;
}

} // namespace CSlice
