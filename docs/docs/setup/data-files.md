---
title: 'Data files'
sidebar_position: 1
---

# Data files

C-Slice uses editable data files for cluster configurations, encoder parameters, color schemes, icons, and audio channel layouts.

In a source checkout, the files are stored under `data`:

```text
data/
  configs/
  codecs/
  parameters/
  encodings/
  output-paths/
  audio-channel-layouts.json
  color-schemes/
  images/
```

In an installed build, the important runtime files are copied next to the executable:

```text
bin/
  C-Slice.exe
  data/
    configs/
    codecs/
    parameters/
    encodings/
    output-paths/
    audio-channel-layouts.json
    color-schemes/
```

## Configuration files

`data/configs/*.json` contains SGCT configurations. C-Slice reads the `nodes` and `windows` entries from the selected file and lists every renderable window in the **Outputs** section.

## Codec settings

`data/codecs/codec-settings.json` contains the startup encoding values of every codec: quality, preset, tune, profile, tile width, APV max data rate, bit depth, GOP, and parameter file. **Preferences > Codecs** edits this file. A codec or value that is missing from the file uses the built-in default. Each entry can have a `notes` text that C-Slice shows on the Codecs page but does not otherwise use.

```json
{
  "version": 1,
  "codecs": {
    "H265": { "preset": "ultrafast", "tune": "fastdecode", "quality": 28, "bitDepth": 10,
              "gopSizeSeconds": 1, "useOnlyIframes": false, "parameterFile": "" },
    "APV":  { "preset": "fast", "quality": 32, "maxBitrateMBps": 400, "profile": "422", "tileWidth": "128",
              "bitDepth": 10, "parameterFile": "" }
  }
}
```

## Parameter files

`data/parameters/*.json` contains optional FFmpeg parameter presets. These files can add codec options, pixel formats, or video filters beyond the main UI controls.

## Encoding configs

`data/encodings/*.json` contains optional encoding configs that assign different encodings to different SGCT windows, for example H.264 for the `GUI` window and Hap for `Node1`-`Node6`. See [Encoding outputs](../media/encoding-outputs.md#per-output-encoding).

C-Slice includes four encoding configs for playback systems that expect a specific long-GOP stream
format. Each applies to every output and uses the parameter file of the same name in
`data/parameters`:

| Encoding config | Stream |
| --- | --- |
| `h264-high422-cavlc.json` | H.264 High 4:2:2, level 4.2, CAVLC, 8-bit |
| `h264-high-cavlc.json` | H.264 High, level 5.2, CAVLC, 8-bit |
| `h265-main10.json` | H.265 Main 10, 4:2:0, 10-bit |
| `h265-main.json` | H.265 Main, 4:2:0, 8-bit |

All four use preset medium, no tune, CRF 20 and `.mkv`. The H.264 configs use x264 motion
search `umh`, range 24, subme 9 and trellis 2. Keyframe spacing and B-frames are the encoder
defaults (keyframes 25–250 frames apart), set in the parameter files, which override the
encoding settings in the UI.

## Output path configs

`data/output-paths/*.json` contains optional output path configs that set the folder, file name suffix and container metadata of each SGCT window output. `example.json` shows the format. See [Output path configs](../workflow/basic-slice.md#output-path-configs).

## Audio channel layouts

`data/audio-channel-layouts.json` defines the named layouts shown in **Tools > Audio Muxer**. Edit this file to rename layouts or adapt channel labels for a venue.