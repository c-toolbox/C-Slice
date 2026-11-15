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

Each codec keeps its own quality, preset, tune, profile, tile size, bit depth, GOP and parameter-file values. When you pick a codec in the **Encoding** section it gets the values it had earlier in the session, otherwise its startup settings from **Preferences > Codecs** (stored in `data/codecs/codec-settings.json`). When a value is outside a codec's range, the nearest valid value is used.

### Codec startup settings

The built-in startup settings are:

| Codec | Startup settings |
| --- | --- |
| H.264, H.265 | CRF 28, preset `ultrafast`, tune `fastdecode`, 10-bit, GOP 1.0 s |
| H.264 NVENC, H.265 NVENC | CQ 26, preset High quality (P6), tune High quality, 10-bit, GOP 1.0 s |
| MPEG-1, MPEG-2, MPEG-4 | QScale 4, GOP 0.5 s |
| VP8 / VP9 | QScale 10 / 24, GOP 1.0 s |
| HAP | format `hap`, parameter file `parameters/hap.json` (12 chunks for multithreaded decoding) |
| ProRes | profile `standard` (422), QScale 0 |
| APV, APV Vulkan | chroma `422`, 10-bit, tile size `auto`, QP 32, preset `medium` (software APV) |
| FFV1 | 10-bit |
| JPEG | QScale 2 |

The ProRes and APV settings target real-time 8K 60 fps playback at a small file size without visible quality loss:

- **ProRes 422 (standard)** is visually lossless for delivery at about two thirds of the HQ data rate (about 3.3 Gbit/s instead of 5 Gbit/s at 8K60). QScale `0` lets the encoder size every frame from the profile, which gives a steady data rate. The 4444 profiles add data and decoding work.
- **APV 422-10** is the lightest APV profile to decode. 12-bit and 4:4:4 add data and decoder work without a visible gain for display output. `auto` tiles split each frame into as many tiles as the Vulkan GPU decoder can decode in parallel. QP 32, the OpenAPV default, gives small files with very little visible loss. For critical content such as dark gradients, lower it (for example to 28), at the cost of larger files and more decoding work. The software APV preset only changes the encoding effort, not the decoding cost.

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

Choose the profile under **Encoding** (labelled **ProRes profile**, **Chroma** or **HAP format**), or with `profile` in an encoding config. Each codec remembers its own choice.

### APV tile size

APV splits each frame into tiles that are encoded and decoded independently. Smaller tiles let a player decode more of a frame in parallel, at a small cost in compression. Set it with **Tile size** under **Encoding**, or with `tileSize` in an encoding config. Each APV codec remembers its own choice.

`auto` is the default. It picks the tile size from the output resolution so that the output decodes fast with FFmpeg's Vulkan (GPU) APV decoder. That decoder decodes each tile on its own, so more, smaller tiles decode faster. `auto` uses as many tiles as a frame can have, but no tiles smaller than 64×48, which only make the file larger.

C-Slice is built against a patched FFmpeg ([eriksunden/FFmpeg](https://github.com/eriksunden/FFmpeg), branch `release/9.1`) that allows up to 64×64 tiles per frame and tiles smaller than 256×128. The APV standard allows at most 20×20 tiles of at least 256×128.

| Output | `auto` with the patched FFmpeg (both encoders) | APV Vulkan, other FFmpeg | APV, other FFmpeg |
| --- | --- | --- | --- |
| 1920×1080 | 64×48 (30×23 tiles) | 96×64 | 256×128 |
| 3840×2160 | 64×48 (60×45 tiles) | 192×112 | 256×128 |
| 8092×2160 | 128×48 (64×45 tiles) | 416×112 | 416×128 |
| 7680×4320 | 128×80 (60×54 tiles) | encoder chooses | 384×224 |

Measured with the Vulkan decoder, more tiles decoded 15–36% faster than the standard 20×20 grid (3840×2160 and 8092×2160), for a 1–7% larger file.

Software APV uses liboapv's unconstrained profile (`422-10-UNCONST`, `444-12-UNCONST`, …) for tiles below 256×128 or more than 20×20 tiles. C-Slice checks at startup of an encode whether the FFmpeg build supports it. Without the patched FFmpeg, software APV keeps to the standard limits, and a tile size outside them is replaced by `auto`.

| Codec | Tile sizes (pixels) |
| --- | --- |
| APV | `auto`, `64x64`, `128x64`, `128x128`, `256x128`, `256x256`, `512x128`, `512x256`, `1024x512`, `2048x1024` |
| APV Vulkan | `auto`, `32x32`, `64x32`, `64x64`, `128x64`, `128x128`, `256x64`, `256x128`, `512x64`, `256x256`, `512x128` |

APV Vulkan takes at most 512×128 or 256×256 per tile. When a tile size would give more tiles per frame than the encoder supports (64×64 with the patched FFmpeg, otherwise 20×20), the encoder enlarges the tiles. Tiles at the right and bottom edges are cut to fit the frame.

Outputs with tiles below 256×128 or more than 20×20 tiles are outside the APV standard. They play with the patched FFmpeg, but other APV decoders, including unpatched FFmpeg, reject them. Choose a size of 256×128 or larger, with at most 20×20 tiles, for files that must play elsewhere.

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

Every field except `name` is optional. If the encoding uses the codec selected in the **Encoding** section, a field you leave out takes the value from that section. Otherwise it takes the value from that codec's settings for the session: its startup settings, or the values it had when it was last picked in the **Encoding** section. For example, `{ "name": "node-playback", "codec": "APV" }` encodes with the APV startup settings.

| Field | Meaning |
| --- | --- |
| `name` | Name used by `outputs` and `default`. |
| `codec` | A codec name as shown in the UI: `H264`, `H265 NVENC`, `Hap`, `ProRes`, `PNG`, … |
| `container` | Output suffix such as `.mp4` or `.mkv`. It is ignored if the codec does not support it. |
| `quality` | CRF, CQ, QScale or QP, depending on the codec. The range depends on the codec (see [Frame rate and quality](#frame-rate-and-quality)). A value outside the range is logged and the nearest valid value is used. |
| `preset` | Encoder preset (libx264/libx265, NVENC, or software APV). |
| `tune` | libx264/libx265 tune, or NVENC tune for NVENC codecs. |
| `profile` | ProRes profile, APV chroma format, or HAP format (see [Codec-specific settings](#codec-specific-settings)). An invalid value is logged and the codec default is used. |
| `tileSize` | APV tile size in pixels, such as `"512x256"`, or `"auto"` (see [Codec-specific settings](#codec-specific-settings)). An invalid value is logged and `auto` is used. |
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
