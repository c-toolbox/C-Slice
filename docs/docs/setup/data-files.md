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
  parameters/
  encodings/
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
    parameters/
    encodings/
    audio-channel-layouts.json
    color-schemes/
```

## Configuration files

`data/configs/*.json` contains SGCT configurations. C-Slice reads the `nodes` and `windows` entries from the selected file and lists every renderable window in the **Outputs** section.

## Parameter files

`data/parameters/*.json` contains optional FFmpeg parameter presets. These files can add codec options, pixel formats, or video filters beyond the main UI controls.

## Encoding configs

`data/encodings/*.json` contains optional encoding configs that assign different encodings to different SGCT windows, for example H.264 for the `GUI` window and Hap for `Node1`-`Node6`. See [Encoding outputs](../media/encoding-outputs.md#per-output-encoding).

## Audio channel layouts

`data/audio-channel-layouts.json` defines the named layouts shown in **Tools > Audio Muxer**. Edit this file to rename layouts or adapt channel labels for a venue.