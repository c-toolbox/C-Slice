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
| MPEG-1, MPEG-2, MPEG-4, JPEG | **QScale** | 1–31 |
| VP8, VP9 | **QScale** (used as CRF) | 0–63 |
| ProRes | **QScale** (fixed quantiser; `0` sizes frames from the profile) | 0–64 |
| APV | **QP** | 0–63 |
| APV Vulkan | **QP** | 0–255 |

Each codec keeps its own quality, preset, tune, profile, tile width, bit depth, GOP and parameter-file values. When you pick a codec in the **Encoding** section it gets the values it had earlier in the session, otherwise its startup settings from **Preferences > Codecs** (stored in `data/codecs/codec-settings.json`). When a value is outside a codec's range, the nearest valid value is used.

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
| APV, APV Vulkan | chroma `422`, 10-bit, tile width `128`, QP 32, preset `fast` and max data rate 400 MB/s (software APV) |
| FFV1 | 10-bit |
| JPEG | QScale 2 |

The ProRes and APV settings target real-time 8K 60 fps playback at a small file size without visible quality loss:

- **ProRes 422 (standard)** is visually lossless for delivery at about two thirds of the HQ data rate (about 3.3 Gbit/s instead of 5 Gbit/s at 8K60). QScale `0` lets the encoder size every frame from the profile, which gives a steady data rate. The 4444 profiles add data and decoding work.
- **APV 422-10** is the lightest APV profile to decode. 12-bit and 4:4:4 add data and decoder work without a visible gain for display output. Tiles 128 pixels wide give many tiles, so the Vulkan GPU decoder can decode them in parallel. Tiles narrower than 256 need the patched FFmpeg and are outside the APV standard; choose `auto` to stay within it (see [Codec-specific settings](#codec-specific-settings)). The 400 MB/s max data rate of software APV keeps busy scenes within the disk bandwidth of the playback machines (see [APV max data rate](#apv-max-data-rate)). QP 32, the OpenAPV default, gives small files with very little visible loss. For critical content such as dark gradients, lower it (for example to 28), at the cost of larger files and more decoding work. The software APV preset only changes the encoding effort, not the decoding cost: `fast` keeps encoding quick, and the slower presets give files that are at most a few percent smaller.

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
- **Picture sizes and frame rates:** MPEG-1 allows at most 4095×4095 pixels and only 23.976, 24, 25, 29.97, 30, 50, 59.94 and 60 fps. With MPEG-2, neither the width nor the height can be a multiple of 4096. MPEG-4 allows at most 8191×8191 pixels. HAP needs a width and height that are multiples of 4. An output that does not fit is skipped, and the log shows the reason. The other outputs are still written, but the job counts as failed.

Choose the profile under **Encoding** (labelled **ProRes profile**, **Chroma** or **HAP format**), or with `profile` in an encoding config. Each codec remembers its own choice.

### APV tile width

APV splits each frame into tiles that are encoded and decoded independently. Smaller tiles let a player decode more of a frame in parallel, at a small cost in compression. Set the tile width with **Tile width** under **Encoding**, or with `tileWidth` in an encoding config. Each APV codec remembers its own choice.

You choose only the tile width. The encoder picks the tile height for each output resolution: the height that splits the frame height into rows of equal height and is closest to the width, so the tiles are close to square and there is no short row at the bottom. When no such height is within 1.5 times the width, the tiles are square and the last row is shorter. Next to **Tile width**, C-Slice shows the tiles of the largest selected output that encodes with the codec, for example *32 × 30 tiles of 128×144 at 4096×4320*. The log shows the tile size that is used for each output.

| Codec | Tile widths (pixels) |
| --- | --- |
| APV | `auto`, `64`, `128`, `256`, `512`, `1024`, `2048` |
| APV Vulkan | `auto`, `64`, `128`, `256`, `512` |

Examples with APV Vulkan and the patched FFmpeg:

| Output | Width `128` | Width `256` |
| --- | --- | --- |
| 1920×1080 | 128×128 (15×9 tiles) | 256×256 (8×5 tiles) |
| 3840×2160 | 128×144 (30×15 tiles) | 256×240 (15×9 tiles) |
| 4096×4320 | 128×144 (32×30 tiles) | 256×240 (16×18 tiles) |
| 7680×4320 | 128×144 (60×30 tiles) | 256×240 (30×18 tiles) |

The default is `128`. `auto` picks one of the listed widths from the largest selected output that encodes with the codec: the smallest width that keeps that output within the 20×20 tiles per frame of the APV standard. That gives as many tiles as the standard allows, for parallel decoding with FFmpeg's Vulkan (GPU) APV decoder, without the larger files and the patched-FFmpeg requirement of more tiles. All outputs of the codec use that width; each output gets its own tile height. When no width keeps the output within 20×20 tiles, `auto` uses the widest one.

| Largest output | `auto`, APV | `auto`, APV Vulkan |
| --- | --- | --- |
| 1920×1080 | 128×128 (15×9 tiles) | 128×128 (15×9 tiles) |
| 3840×2160 | 256×240 (15×9 tiles) | 256×240 (15×9 tiles) |
| 4096×4320 | 256×240 (16×18 tiles) | 256×240 (16×18 tiles) |
| 8092×2160 | 512×432 (16×5 tiles) | 512×128 (16×17 tiles) |
| 7680×4320 | 512×480 (15×9 tiles) | 512×96 (15×45 tiles) |

APV Vulkan takes at most 32×16 macroblocks (512×256 pixels) and 256 macroblocks per tile, so wide tiles get a lower height. At 7680×4320 and larger it cannot stay within 20×20 tiles, so `auto` uses width 512 and the output is outside the APV standard. Use software APV for such outputs when they must play outside C-Slice.

C-Slice is built against a patched FFmpeg ([eriksunden/FFmpeg](https://github.com/eriksunden/FFmpeg), branch `release/9.1`) that allows up to 64×64 tiles per frame and tiles smaller than 256×128. The APV standard allows at most 20×20 tiles of at least 256×128. Measured with the Vulkan decoder, more tiles than the 20×20 grid decoded 15–36% faster (3840×2160 and 8092×2160), for a 1–7% larger file. Choose a smaller width than `auto` to get them.

Software APV uses liboapv's unconstrained profile (`422-10-UNCONST`, `444-12-UNCONST`, …) for tiles below 256×128 or more than 20×20 tiles. C-Slice checks at startup of an encode whether the FFmpeg build supports it. Without the patched FFmpeg, software APV keeps to the standard limits and widens or heightens the tiles to fit them.

A tile width that the frame or the encoder cannot use is changed to the nearest one that fits, and the log says so. Tiles at the right and bottom edges are cut to fit the frame.

Outputs with tiles below 256×128 or more than 20×20 tiles are outside the APV standard. `auto` stays within 20×20 tiles, but for outputs up to 2560 pixels wide it picks tiles narrower than 256. They play with the patched FFmpeg, but other APV decoders, including unpatched FFmpeg, reject them. For files that must play elsewhere, use software APV with an unpatched FFmpeg, or a tile width of 256 or more and check in the log that there are at most 20×20 tiles.

### APV max data rate

APV encodes every frame at a fixed QP, so busy scenes, such as film grain, give much larger frames than calm ones. Both reading and decoding a frame take longer the larger it is, so a long busy scene can need more than the playback machine's storage or decoder can sustain. **Max data rate** under **Encoding** (software APV only) caps it:

- Every frame is encoded at the QP that is set. A frame larger than the cap allows at the output frame rate is encoded again at QP +3, then +6, +9 and so on, up to 63, until it fits.
- Frames under the cap are not changed, so only the busy scenes lose quality, and only they take extra encoding time.
- The cap is in MB/s, with MB = 1,000,000 bytes. Next to it, C-Slice shows the frame size it allows, for example *7.51 MB per frame at 59.94 fps* for 450 MB/s.
- The default is 400 MB/s; `0` is no cap. Set it per output with `maxBitrateMBps` in an encoding config, or as the APV startup setting on the **Codecs** page.

The log of each output says how many frames were over the cap, the largest frame at the set QP and the highest QP that was used. A frame that is still over the cap at QP 63 is written at QP 63 and counted.

FFmpeg's APV bitrate setting (`-b:v`) is not used for this: it gives every frame the same budget and can make busy frames even larger. APV Vulkan has no cap.

## Presets and tune

Software H.264/H.265 exposes FFmpeg/libx preset and tune values. NVENC exposes NVIDIA preset levels and tune modes. Slower presets usually improve compression efficiency but increase encoding time. For H.265 on an RTX 5080, **Balanced quality (P5)** is almost three times as fast as **High quality (P6)**, at nearly the same size and quality.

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
| `tileWidth` | APV tile width in pixels, such as `"128"`, or `"auto"`; the tile height is chosen for the output resolution (see [Codec-specific settings](#codec-specific-settings)). An invalid value is logged and `auto` is used. |
| `maxBitrateMBps` | Software APV: the data rate cap in MB/s, `0` for none (see [APV max data rate](#apv-max-data-rate)). |
| `bitDepth` | `8` or `10` for H.264/H.265 and FFV1; `10` or `12` for APV. Other values use the nearest supported depth. |
| `nvencHardwareFrames` | Use CUDA frames for NVENC even when they first have to be read back from OpenGL. When possible, NVENC takes the frames straight from OpenGL without this option. |
| `useOnlyIframes`, `gopSizeSeconds` | Keyframe control, as in the UI. Ignored by intra-only codecs (ProRes, APV, HAP, FFV1). |
| `parameterFile` | FFmpeg parameter JSON. A relative path is looked up next to the encoding config first, then in `data`. `""` means no parameter file, even if one is set in the UI. |

### Window mapping

- `outputs` entries use either `"window": "<name>"` or `"windows": [ ... ]`, together with `"encoding": "<name>"`. Window names are case-sensitive and must match the SGCT window `name`.
- The optional top-level `"default": "<encoding name>"` applies to every window that is not listed.
- Windows that are not listed, when no `default` is given, use the **Encoding** section settings.

Frame rate is shared by all outputs. Movie and still-image codecs can be mixed: for example, one window can write PNG frames while the others write movies. The C-Opy manifest records the correct file pattern for each output.

On the node command line, a per-output encoding appears as `-out-encoding <window>` followed by that output's complete set of encoding arguments (`-codec`, `-constantquality`, `-preset`, …). The block ends at the first argument that is not an encoding argument. It starts from the built-in defaults, not from the global encoding arguments.
