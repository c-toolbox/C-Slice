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
- APV, APV Vulkan (when the FFmpeg build provides the encoder)
- PNG, JPEG, TGA

Movie codecs write video containers. PNG, JPEG, and TGA write still-image sequences. FFV1 outputs to Matroska (.mkv) containers.

## Frame rate and quality

Movie codecs use the selected frame rate. The UI provides 30, 60, and custom numerator/denominator controls.

Quality controls depend on codec. Lower values give higher quality in every case:

| Codec | Control | Range |
| --- | --- | --- |
| H.264, H.265 | **CRF** | 0–51 |
| H.264 NVENC, H.265 NVENC | **CQ** | 0–51 |
| MPEG-1, MPEG-2, MPEG-4 | **QScale** | 1–31 |
| VP8, VP9 | **QScale** (used as CRF) | 0–63 |
| ProRes | **QScale** (fixed quantiser; `0` sizes frames from the profile) | 0–64 |
| APV | **QP** | 0–63 |
| APV Vulkan | **QP** | 0–255 |

MPEG, VP8/VP9, ProRes and APV share one QScale value in the UI. When it is outside a codec's range, the nearest valid value is used.

HAP and FFV1 have no quality setting. FFV1 is lossless, and HAP quality is set by its format.

## Codec-specific settings

Some settings only apply to some codecs. The UI and the encoding config editor show only the settings that the chosen codec uses.

| Codec | Profile | Bit depth | GOP / I-frames | Preset / tune |
| --- | --- | --- | --- | --- |
| H.264, H.265 (and NVENC) | – | 8 or 10 | yes | yes |
| FFV1 | – | 8 or 10 | no (every frame is a keyframe) | – |
| ProRes | `hq` (default), `proxy`, `lt`, `standard`, `4444`, `4444xq` | always 10 | no | – |
| APV | `422` (default) or `444` chroma | 10 or 12 | no | preset only (software APV) |
| APV Vulkan | `422` (default) or `444` chroma | 10 or 12 | no | – |
| HAP | `hap` (default), `hap_alpha`, `hap_q` | – | no | – |

- **ProRes:** the `4444` profiles encode 4:4:4 chroma, and the others encode 4:2:2.
- **APV:** the chroma format and bit depth together give the APV profile, for example `422-10` or `444-12`.
- **HAP:** `hap_q` gives higher quality at about twice the size of `hap`. Use `hap_alpha` only when the output needs alpha. Other HAP options, such as `chunks`, go in a parameter JSON file.

The profile is set in an encoding config. Outputs that use the **Encoding** section get the codec's default profile.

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
      "profile": "hap_q",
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
| `quality` | CRF, CQ, QScale or QP, depending on the codec. The range depends on the codec (see [Frame rate and quality](#frame-rate-and-quality)). A value outside the range is logged and the nearest valid value is used. |
| `pixrate` | Pixel rate for codecs without a quality setting. |
| `preset` | Encoder preset (libx264/libx265, NVENC, or software APV). |
| `tune` | libx264/libx265 tune, or NVENC tune for NVENC codecs. |
| `profile` | ProRes profile, APV chroma format, or HAP format (see [Codec-specific settings](#codec-specific-settings)). An invalid value is logged and the codec default is used. |
| `bitDepth` | `8` or `10` for H.264/H.265 and FFV1; `10` or `12` for APV. Other values use the nearest supported depth. |
| `nvencHardwareFrames` | Use the CUDA hardware-frame input path for NVENC. |
| `useOnlyIframes`, `gopSizeSeconds` | Keyframe control, as in the UI. Ignored by intra-only codecs (ProRes, APV, HAP, FFV1). |
| `parameterFile` | FFmpeg parameter JSON. A relative path is looked up next to the encoding config first, then in `data`. `""` means no parameter file, even if one is set in the UI. |

### Window mapping

- `outputs` entries use either `"window": "<name>"` or `"windows": [ ... ]`, together with `"encoding": "<name>"`. Window names are case-sensitive and must match the SGCT window `name`.
- The optional top-level `"default": "<encoding name>"` applies to every window that is not listed.
- Windows that are not listed, when no `default` is given, use the **Encoding** section settings.

Frame rate is shared by all outputs. Movie and still-image codecs can be mixed: for example, one window can write PNG frames while the others write movies. The C-Opy manifest records the correct file pattern for each output.

On the node command line, a per-output encoding appears as `-out-encoding <window>` followed by that output's complete set of encoding arguments (`-codec`, `-constantquality`, `-preset`, …). The block ends at the first argument that is not an encoding argument. It starts from the built-in defaults, not from the global encoding arguments.
