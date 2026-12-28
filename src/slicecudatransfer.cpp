/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "slicecudatransfer.h"

#if CSLICE_HAS_CUDA_INTEROP
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif
#include <ffnvcodec/dynlink_loader.h>
extern "C" {
#include <libavutil/hwcontext_cuda.h>
}

#include <cstdio>
#include <string>

namespace {

struct FreeFunctions {
    void operator()(CudaFunctions *functions) const { cuda_free_functions(&functions); }
};
using Functions = std::unique_ptr<CudaFunctions, FreeFunctions>;

Functions loadFunctions()
{
    CudaFunctions *functions = nullptr;
    return cuda_load_functions(&functions, nullptr) == 0 ? Functions(functions) : nullptr;
}

std::string ffmpegError(int code)
{
    char text[AV_ERROR_MAX_STRING_SIZE] = "";
    av_strerror(code, text, sizeof(text));
    return text;
}

bool succeeded(const CudaFunctions &cuda, CUresult result, const char *what)
{
    if (result == CUDA_SUCCESS) {
        return true;
    }
    const char *name = nullptr;
    cuda.cuGetErrorName(result, &name);
    std::fprintf(stderr, "CUDA: %s failed (%s)\n", what, name ? name : "unknown error");
    return false;
}

// Makes a CUDA context the one of this thread until the end of the scope.
class CurrentContext {
public:
    CurrentContext(const CudaFunctions &cuda, CUcontext context)
        : m_cuda(cuda)
        , m_pushed(succeeded(cuda, cuda.cuCtxPushCurrent(context), "Using the CUDA device"))
    {
    }
    CurrentContext(const CurrentContext &) = delete;
    CurrentContext &operator=(const CurrentContext &) = delete;
    ~CurrentContext()
    {
        if (m_pushed) {
            CUcontext context = nullptr;
            m_cuda.cuCtxPopCurrent(&context);
        }
    }
    explicit operator bool() const { return m_pushed; }

private:
    const CudaFunctions &m_cuda;
    bool m_pushed;
};

} // namespace

namespace CSlice {

struct SliceCudaTransfer::Private {
    Functions cuda;
    BufferRef hardwareFrames;
    CUcontext context = nullptr;
    CUstream stream = nullptr;
    std::vector<SliceYuvConverter::Plane> planes;
    std::vector<CUgraphicsResource> textures;
    std::vector<CUevent> copied;
};

BufferRef SliceCudaTransfer::createDevice()
{
    const Functions cuda = loadFunctions();
    if (!cuda || cuda->cuInit(0) != CUDA_SUCCESS) {
        return nullptr;
    }
    unsigned int openGlDeviceCount = 0;
    CUdevice openGlDevice = 0;
    if (cuda->cuGLGetDevices(&openGlDeviceCount, &openGlDevice, 1, CU_GL_DEVICE_LIST_ALL) != CUDA_SUCCESS || openGlDeviceCount == 0) {
        return nullptr;
    }

    int deviceCount = 0;
    cuda->cuDeviceGetCount(&deviceCount);
    for (int i = 0; i < deviceCount; ++i) {
        CUdevice device = 0;
        if (cuda->cuDeviceGet(&device, i) != CUDA_SUCCESS || device != openGlDevice) {
            continue;
        }
        AVBufferRef *result = nullptr;
        const int ret = av_hwdevice_ctx_create(&result, AV_HWDEVICE_TYPE_CUDA, std::to_string(i).c_str(), nullptr, 0);
        if (ret < 0) {
            std::fprintf(stderr, "Could not create the CUDA device for NVENC: %s\n", ffmpegError(ret).c_str());
            return nullptr;
        }
        return BufferRef(result);
    }
    return nullptr;
}

SliceCudaTransfer::SliceCudaTransfer()
    : d(std::make_unique<Private>())
{
}

SliceCudaTransfer::~SliceCudaTransfer()
{
    if (!d->context) {
        return;
    }
    const CurrentContext current(*d->cuda, d->context);
    if (!current) {
        return;
    }
    if (d->stream) {
        d->cuda->cuStreamSynchronize(d->stream);
    }
    for (CUgraphicsResource texture : d->textures) {
        d->cuda->cuGraphicsUnregisterResource(texture);
    }
    for (CUevent event : d->copied) {
        d->cuda->cuEventDestroy(event);
    }
    if (d->stream) {
        d->cuda->cuStreamDestroy(d->stream);
    }
}

bool SliceCudaTransfer::initialize(AVBufferRef *hardwareFrames, const std::vector<SliceYuvConverter::Plane> &planes, int copyCount)
{
    d->cuda = loadFunctions();
    if (!d->cuda || !hardwareFrames) {
        return false;
    }
    d->hardwareFrames.reset(av_buffer_ref(hardwareFrames));
    const auto *frames = reinterpret_cast<const AVHWFramesContext *>(hardwareFrames->data);
    d->context = static_cast<const AVCUDADeviceContext *>(frames->device_ctx->hwctx)->cuda_ctx;
    const CurrentContext current(*d->cuda, d->context);
    if (!current || !succeeded(*d->cuda, d->cuda->cuStreamCreate(&d->stream, CU_STREAM_NON_BLOCKING), "Creating a stream")) {
        return false;
    }

    d->planes = planes;
    for (const SliceYuvConverter::Plane &plane : planes) {
        CUgraphicsResource texture = nullptr;
        if (!succeeded(*d->cuda, d->cuda->cuGraphicsGLRegisterImage(&texture, plane.texture, GL_TEXTURE_2D, CU_GRAPHICS_REGISTER_FLAGS_READ_ONLY), "Sharing a texture with OpenGL")) {
            return false;
        }
        d->textures.push_back(texture);
    }
    for (int i = 0; i < copyCount; ++i) {
        CUevent event = nullptr;
        if (!succeeded(*d->cuda, d->cuda->cuEventCreate(&event, CU_EVENT_DISABLE_TIMING), "Creating an event")) {
            return false;
        }
        d->copied.push_back(event);
    }
    return true;
}

FramePtr SliceCudaTransfer::start(int copy)
{
    FramePtr frame(av_frame_alloc());
    if (!frame) {
        return nullptr;
    }
    const int ret = av_hwframe_get_buffer(d->hardwareFrames.get(), frame.get(), 0);
    if (ret < 0) {
        std::fprintf(stderr, "Could not allocate a frame for NVENC: %s\n", ffmpegError(ret).c_str());
        return nullptr;
    }

    const CudaFunctions &cuda = *d->cuda;
    const CurrentContext current(cuda, d->context);
    const auto count = static_cast<unsigned int>(d->textures.size());
    if (!current || !succeeded(cuda, cuda.cuGraphicsMapResources(count, d->textures.data(), d->stream), "Taking over the textures from OpenGL")) {
        return nullptr;
    }
    bool ok = true;
    for (std::size_t i = 0; ok && i < d->planes.size(); ++i) {
        CUDA_MEMCPY2D plane = {};
        ok = succeeded(cuda, cuda.cuGraphicsSubResourceGetMappedArray(&plane.srcArray, d->textures[i], 0, 0), "Reading a texture");
        if (ok) {
            plane.srcMemoryType = CU_MEMORYTYPE_ARRAY;
            plane.dstMemoryType = CU_MEMORYTYPE_DEVICE;
            plane.dstDevice = reinterpret_cast<CUdeviceptr>(frame->data[i]);
            plane.dstPitch = static_cast<std::size_t>(frame->linesize[i]);
            plane.WidthInBytes = static_cast<std::size_t>(d->planes[i].rowBytes());
            plane.Height = static_cast<std::size_t>(d->planes[i].size.y);
            ok = succeeded(cuda, cuda.cuMemcpy2DAsync(&plane, d->stream), "Copying a frame");
        }
    }
    ok = succeeded(cuda, cuda.cuGraphicsUnmapResources(count, d->textures.data(), d->stream), "Giving the textures back to OpenGL") && ok;
    ok = ok && succeeded(cuda, cuda.cuEventRecord(d->copied[static_cast<std::size_t>(copy)], d->stream), "Marking a frame");
    return ok ? std::move(frame) : nullptr;
}

SliceCudaTransfer::Progress SliceCudaTransfer::progress(int copy) const
{
    const CudaFunctions &cuda = *d->cuda;
    const CurrentContext current(cuda, d->context);
    if (!current) {
        return Progress::Failed;
    }
    const CUresult result = cuda.cuEventQuery(d->copied[static_cast<std::size_t>(copy)]);
    if (result == CUDA_ERROR_NOT_READY) {
        return Progress::Copying;
    }
    return succeeded(cuda, result, "Waiting for a frame") ? Progress::Finished : Progress::Failed;
}

} // namespace CSlice

#else // CSLICE_HAS_CUDA_INTEROP

namespace CSlice {

struct SliceCudaTransfer::Private {
};

BufferRef SliceCudaTransfer::createDevice()
{
    return nullptr;
}

SliceCudaTransfer::SliceCudaTransfer() = default;
SliceCudaTransfer::~SliceCudaTransfer() = default;

bool SliceCudaTransfer::initialize(AVBufferRef *, const std::vector<SliceYuvConverter::Plane> &, int)
{
    return false;
}

FramePtr SliceCudaTransfer::start(int)
{
    return nullptr;
}

SliceCudaTransfer::Progress SliceCudaTransfer::progress(int) const
{
    return Progress::Failed;
}

} // namespace CSlice

#endif // CSLICE_HAS_CUDA_INTEROP
