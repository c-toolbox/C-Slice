---
title: 'Troubleshooting'
sidebar_position: 3
---

# Troubleshooting

This page collects common C-Slice setup and runtime problems.

## No outputs are listed

Check that the selected SGCT JSON file contains `nodes` with `windows` entries. Also confirm that the file can be opened from the path shown in the **SGCT config** field.

## Image sequence range is wrong

Use consistently numbered files and select an image from the intended sequence. If left and right ranges differ, check missing files and naming conventions.

## Verify reports failed files

Open the failed files from the Progress panel. Re-export or replace damaged images, then run **Verify** again.

## Audio muxing fails

Make sure `ffmpeg.exe` is next to C-Slice or available on `PATH`. Also confirm that checked channels have input files and that the output WAV path is writable.

## Output folders are not created

Check write permissions and available disk space in the selected output directory. Avoid protected system folders for production output.

## NVENC encoding fails

Confirm that the machine has a compatible NVIDIA GPU and driver. If the job must continue on another machine, switch to a software codec or still-image output.

## Render speed is unstable

Run a short benchmark with **Run without encoding**. If that is stable, the encoder is the bottleneck. If it is still unstable, tune loading threads, GPU slots, disk location, and memory usage.

## Slicing slows down or stops

Each run writes everything the node prints to `<output directory>/logs/cslice_node_<kind>_<date>_<time>.log`. The **Node log** line in the Progress panel shows the exact path. Look for these lines:

- `Throughput rendered … frames/s | LoadThroughput … MB/s … read avg … ms … decode avg … ms`: printed every 10 seconds. If read time is far above decode time and MB/s is flat (for example around 250 MB/s), the input storage or network is the bottleneck. Heavy frames simply take longer, so copy the sequence to local NVMe for faster runs.
- `SlowRead` / `SlowDecode`: a single image took more than 10 seconds to read or decode. The line names the worker, the frame and the file.
- `DecodeFailed`: an image could not be decoded. The line includes the reason.
- `Stall no rendered frame for …s`: printed when no frame has been rendered for 30 seconds, followed by `Stall LoaderState/LoaderSource/LoaderSlot` lines. They show what the render thread is waiting for (input frame, readback slot or encoder) and, for each loader slot, which file it has been working on and for how long. A slot stuck in `Decoding` for minutes on one file usually means a hung network read.
- `ReadTimeout`: a read was blocked for 60 seconds, for example because a network share stopped responding. C-Slice cancels the read so it can be tried again.
- `ReadWait` / `ReadRecovered`: an image could not be read and the share or drive it is on does not answer (it is disconnected, unplugged or hung). C-Slice does not fail the frame. It retries after 5, 10 and 20 seconds, then every 30 seconds, and repeats the `ReadWait` line every 5 minutes. When the share is back, the read succeeds, `ReadRecovered` says after how long, and the job continues by itself. **Abort** stops the job while it waits.
- `ReadRetry`: an image could not be read although its share answers. C-Slice tries the file again, up to 3 attempts in total. If every attempt fails, for example because the file is missing, the frame fails and is handled according to the **Image errors** setting (abort, pause or continue). With *pause*, **Resume** reads the failed frame again.

Set the environment variable `CSLICE_STALL_SECONDS` to change the 30-second stall threshold, and `CSLICE_READ_TIMEOUT_SECONDS` to change the 60-second read timeout (`0` turns read cancellation off). Read cancellation is only available on Windows.

While no frame has been rendered for 30 seconds, the remaining time in the Progress panel shows *unknown, no progress for …* instead of a growing estimate. When frames are rendered again, the estimate resumes without counting the time spent waiting.

### Abort does not stop the node

**Abort** asks the node to stop. If it is still running after 3 seconds, the process is killed. A process that is blocked on an unresponsive network drive cannot always finish exiting. After another 10 seconds C-Slice detaches it and logs its PID, so you can start a new job. The detached process may still be listed in Task Manager, and may keep its output files locked, until the drive responds again. End it there if it does not go away.

## Video input

### Metadata does not populate the frame range

Press **Read metadata** after choosing a video file. If the fields remain empty, check that MPV can open the file by opening it in the **Video Preview** window. Confirm the file path is accessible and not locked by another process.

### The CPU decodes the video in hardware mode

With **Video decoding mode** *Hardware* or *Hybrid*, the log tells which decoder is used. If it says `is decoded on the CPU`, MPV has no hardware decoder that it can use for this video. It needs one for the codec, profile and size of the video in the GPU, the driver and `libmpv`. MPV gets its decoders from the FFmpeg that `libmpv` was built with, which must have been built with `nvdec` (NVIDIA) or `d3d11va`.

### Decoding artifacts or wrong frames

Switch **Video decoding mode** from *Hardware* to *Software* in the Performance section. Some GPUs or drivers produce artifacts with hardware-accelerated decoding for specific codecs or resolutions.

### Stereo hardware decoding fails

If hardware decoding works for mono but not for stereo, set **Video decoding mode** to *Hybrid*. This uses hardware for the left eye and software for the right eye, which avoids the dual-stream constraint on some GPUs.

### Video preview does not open

Confirm that MPV is available to C-Slice. In packaged builds, MPV libraries should be included. Check the log for missing library errors.