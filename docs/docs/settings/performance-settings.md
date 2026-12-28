---
title: 'Performance settings'
sidebar_position: 2
---

# Performance settings

The **Advanced** section controls how much parallel work C-Slice schedules for loading, rendering, capture, and encoding.

## Encoder threads

**Encoder threads** is the maximum encoder thread count per output window. High values can help software codecs, but many selected windows can multiply the total CPU load quickly. Software H.265 outputs share the CPU threads by picture size, so for them this is only an upper limit.

PNG, JPEG and TGA outputs compress one image per thread, so several frames are written at the same time. **Encoder threads** is the number of images per window. All windows together compress at most as many images as the CPU has threads. Each image needs memory for that, up to about 150 MB at 4096×4320 pixels, so lower the setting if the machine runs out of memory.

## Capture GPU slots

**Capture GPU Slots** controls GPU readback buffering per window. Increase it when capture stalls, but remember that more slots consume more GPU memory.

## Loading threads and memory

**Loading threads** controls how many image loading jobs can run in parallel. This applies to image sequence input. **Load Max CPU/RAM %** limits decoded image cache pressure.

Decoding a large image keeps a thread busy for a while: an 8K PNG takes about 0.4 seconds. 8 threads are enough for software H.265. NVENC with a fast preset (P5 or lower) can use 16 or more.

If the machine starts paging memory to disk, reduce loading threads or the memory percentage.

## Loader GPU slots

**Loader GPU Slots** controls the texture upload ring buffer. Increase it when loading is fast but rendering waits for texture availability.

## Video decoding mode

When **Input type** is set to *Video*, the **Video decoding mode** control sets how MPV decodes the source file:

- **Software** — CPU decoding. Compatible with all systems. Use this as a fallback if hardware decoding causes artifacts or errors.
- **Hardware** — GPU-accelerated decoding. Requires a compatible GPU and driver, and a `libmpv` with a hardware decoder for them. MPV decodes on the CPU when it has none for the video. The log tells which decoder is used.
- **Hybrid** — Hardware decoding for the left-eye video, software decoding for the right-eye video. Use this when the GPU cannot sustain two concurrent hardware-decode streams in stereo mode.

## Benchmark modes

Enable **Run without encoding** to test loading, rendering, capture, and readback without encoder cost.

Enable **Run without readback** while running without encoding to test loading and rendering only.

Use benchmark modes on short frame ranges when tuning a workstation.