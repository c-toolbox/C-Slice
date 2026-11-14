---
title: 'Encoding outputs'
sidebar_position: 4
---

# Encoding outputs

C-Slice uses FFmpeg for output encoding. Each selected SGCT window is encoded independently, so the total encoder load depends on frame size, output count, codec, and quality settings.

## Codecs

The UI exposes these codec choices:

- MPEG-1, MPEG-2, MPEG-4
- H264, H265
- H264 NVENC, H265 NVENC
- VP8, VP9
- FFV1 (lossless)
- Hap
- ProRes
- PNG, JPEG, TGA

Movie codecs write video containers. PNG, JPEG, and TGA write still-image sequences. FFV1 outputs to Matroska (.mkv) containers.

## Frame rate and quality

Movie codecs use the selected frame rate. The UI provides 30, 60, and custom numerator/denominator controls.

Quality controls depend on codec:

- H.264 and H.265 software codecs use **CRF**.
- H.264 NVENC and H.265 NVENC use **CQ**.
- Other quality-based codecs use **QScale**.
- Some codecs expose **Pixel rate** instead of quality.

## Presets and tune

Software H.264/H.265 exposes FFmpeg/libx preset and tune values. NVENC exposes NVIDIA preset levels and tune modes. Slower presets usually improve compression efficiency but increase encoding time.

## Parameter JSON

Optional parameter files in `data/parameters` can add lower-level FFmpeg options. A parameter file can contain codec options, pixel formats, and video filters:

```json
{
  "codecParameters": {
    "options": [
      { "name": "tune", "value": "fastdecode" }
    ],
    "pixelFormats": [],
    "videoFilters": []
  }
}
```

Use parameter JSON files for production presets that should be reused across jobs.

## Per-output encoding

By default every selected output uses the encoding set in the **Encoding** section. An **encoding config** lets outputs use different encodings, for example H.264 for a `GUI` preview window and Hap for the playback windows `Node1`-`Node6`.

An encoding config is a JSON file, kept next to the SGCT configurations in `data/encodings`. It lists named encodings and pairs them with SGCT window names:

```json
{
  "version": 1,
  "encodings": [
    {
      "name": "gui-preview",
      "codec": "H264",
      "container": ".mp4",
      "quality": 23,
      "preset": "fast",
      "tune": "fastdecode",
      "parameterFile": ""
    },
    {
      "name": "node-playback",
      "codec": "Hap",
      "parameterFile": "parameters/hap.json"
    }
  ],
  "outputs": [
    { "window": "GUI", "encoding": "gui-preview" },
    { "windows": [ "Node1", "Node2", "Node3", "Node4", "Node5", "Node6" ], "encoding": "node-playback" }
  ]
}
```

Choose the file under **Encoding > Encoding config** (or **File > Choose Encoding Config…**). The **Outputs** list then shows the encoding and codec for each window, and a status message lists the assignments. It also names any window in the encoding config that the current SGCT config does not have.

### Editing in C-Slice

You can also build an encoding config without editing JSON. Open **File > Edit Encoding Config…**, or click the edit button next to the **Encoding config** field.

- **Encodings** (left): **Add from current settings** adds an encoding that copies the current **Encoding** section. Use **Duplicate** and **Remove** to manage the list.
- **Encoding** (middle): edits the selected encoding. A checkbox next to a setting stores that setting in the encoding; unchecked settings use the **Encoding** section values. Only the settings that apply to the chosen codec are shown.
- **Outputs** (right): choose an encoding for each SGCT window in the current config. Windows that are named in the file but are not in the current SGCT config are listed dimmed and kept. **Default for windows without an encoding** sets `default`.
- **Save** / **Save As…** writes the JSON file and makes it the active encoding config. **Open…** loads another file and **New** starts an empty one. Unsaved edits are kept if you close the editor and open it again.

### Encoding fields

Every field except `name` is optional. A field you leave out takes the value from the **Encoding** section, using the value that matches the encoding's codec. For example, an NVENC encoding without `quality` uses the CQ value, and one without `preset` uses the NVENC preset.

| Field | Meaning |
| --- | --- |
| `name` | Name used by `outputs` and `default`. |
| `codec` | A codec name as shown in the UI: `H264`, `H265 NVENC`, `Hap`, `ProRes`, `PNG`, … |
| `container` | Output suffix such as `.mp4` or `.mkv`. It is ignored if the codec does not support it. |
| `quality` | CRF, CQ, or QScale, depending on the codec. |
| `pixrate` | Pixel rate for codecs without a quality setting. |
| `preset` | Encoder preset (libx264/libx265, NVENC, or APV). |
| `tune` | libx264/libx265 tune, or NVENC tune for NVENC codecs. |
| `bitDepth` | `8` or `10` for codecs that support it. |
| `nvencHardwareFrames` | Use the CUDA hardware-frame input path for NVENC. |
| `useOnlyIframes`, `gopSizeSeconds` | Keyframe control, as in the UI. |
| `parameterFile` | FFmpeg parameter JSON. A relative path is looked up next to the encoding config first, then in `data`. `""` means no parameter file, even if one is set in the UI. |

### Window mapping

- `outputs` entries use either `"window": "<name>"` or `"windows": [ ... ]`, together with `"encoding": "<name>"`. Window names are case-sensitive and must match the SGCT window `name`.
- The optional top-level `"default": "<encoding name>"` applies to every window that is not listed.
- Windows that are not listed, when no `default` is given, use the **Encoding** section settings.

Frame rate is shared by all outputs. Movie and still-image codecs can be mixed: for example, one window can write PNG frames while the others write movies. The C-Opy manifest records the correct file pattern for each output.

On the node command line, a per-output encoding appears as `-out-encoding <window>` followed by that output's complete set of encoding arguments (`-codec`, `-constantquality`, `-preset`, …). The block ends at the first argument that is not an encoding argument. It starts from the built-in defaults, not from the global encoding arguments.
