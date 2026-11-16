---
title: 'Preferences'
sidebar_position: 1
---

# Preferences

Open **Tools > Preferences** to store startup defaults for future C-Slice jobs. Preferences do not replace the current job controls; they set the values that new sessions start with.

The dialog is split into pages. At the top, **Preset** loads or saves a named snapshot of all values in `data/presets`.

## General

- **SGCT configurations**: separate default SGCT files for mono/2D and stereo/3D output. Use production-specific configuration files here when most work targets the same venue.
- **Startup folders**: the first left-input, right-input, and output folders, and the [output path config](../workflow/basic-slice.md#output-path-configs) that sets per-output folders and file name suffixes. Empty values let C-Slice use standard system locations and the last-used dialog folders.
- **Video input**: the video decoding mode and the frame rate tolerance for detecting standard input rates.
- **After slicing**: open each finished slice in C-Opy.

## Mapping

The default surface type, dome or sphere radius, dome FOV, dome/sphere layer rotation, and plane orientation, position and size.

## Encoding

The codec C-Slice starts with, the Matroska preference, the output frame rate, the NTSC frame-rate preference, and the encoding config for per-output encodings. **Codec settings…** opens the startup codec on the **Codecs** page.

## Codecs

Each codec has its own startup settings, stored in `data/codecs/codec-settings.json`. Pick a codec to see its settings. Only the settings that apply to the codec are shown: preset, tune, CUDA hardware frames, quality (CRF, CQ, QScale or QP), bit depth, profile, tile width, GOP size, and parameter file.

A codec gets these values when C-Slice starts with it, and when you pick it in the main window's **Encoding** section for the first time in a session. Values you change in the main window are kept for that codec until C-Slice restarts or the startup values are reloaded.

- **Defaults** restores the built-in settings of the shown codec. See [Codec startup settings](../media/encoding-outputs.md#codec-startup-settings) for the built-in values.
- **Use current** copies the main window's **Encoding** section values, when the shown codec is the codec selected there.

## Performance

Encoder, loading and capture GPU threads, the image size warning, and the image error behavior.

## Saving

**Save Startup Values** saves every page, including the codec settings of all codecs, and applies them to the main window. **Reload Saved** discards unsaved changes. **Defaults** shows the built-in values of every page and every codec; nothing is saved until you click **Save Startup Values**.
