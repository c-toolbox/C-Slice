/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef CSLICE_SLICECUDATRANSFER_H
#define CSLICE_SLICECUDATRANSFER_H

#include "sliceencoder.h"
#include "sliceyuvconverter.h"

#include <memory>
#include <vector>

namespace CSlice {

// Copies converted video frames from OpenGL textures to CUDA frames, which NVENC encodes without
// a detour through the computer's main memory.
//
// Needs the OpenGL context of the converter to be current, except for progress().
class SliceCudaTransfer {
public:
    enum class Progress { Copying, Finished, Failed };

    // The CUDA device that the current OpenGL context runs on. Returns null when there is none,
    // or when C-Slice was built without the headers that this needs.
    static BufferRef createDevice();

    SliceCudaTransfer();
    SliceCudaTransfer(const SliceCudaTransfer &) = delete;
    SliceCudaTransfer &operator=(const SliceCudaTransfer &) = delete;
    ~SliceCudaTransfer();

    // hardwareFrames is where the encoder allocates its frames, copyCount how many copies there
    // can be at the same time.
    bool initialize(AVBufferRef *hardwareFrames, const std::vector<SliceYuvConverter::Plane> &planes, int copyCount);
    // Starts copying the planes to a new frame. The copy waits for the OpenGL commands issued so
    // far, and OpenGL commands issued later wait for the copy. Returns null when that failed.
    FramePtr start(int copy);
    // Whether a copy is done, and with it all OpenGL commands issued before it. Never waits.
    Progress progress(int copy) const;

private:
    struct Private;
    std::unique_ptr<Private> d;
};

} // namespace CSlice

#endif // CSLICE_SLICECUDATRANSFER_H
