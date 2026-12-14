---
title: 'Basic slice'
sidebar_position: 1
---

# Basic slice

This is the normal workflow for rendering a source into per-window outputs.

1. Open C-Slice.
1. In the **Input sequence** panel, confirm **Input type** is correct: *Image sequence* for numbered still images, or *Video* for a video file.
1. Choose **Left/input** and select the source: one image from the numbered sequence (image sequence mode) or the video file (video mode).
1. Enable **Use right-eye input** and choose a right-eye source if the job uses separate left and right inputs.
1. Confirm **Start**, **Stop**, and **Step**. For video input, press **Read metadata** first to populate the frame range from the file.
1. Choose an output **Directory** and **Base name**.
1. Choose the **SGCT config** for the target display setup.
1. Select the output windows to render.
1. Choose **Map onto**, stereo layout, radius, FOV, rotation, plane settings, or ROI as needed.
1. Choose codec, container, frame rate, quality, preset, tune, bit depth, and optional parameter JSON.
1. Press **Verify** (image sequence input only).
1. Press **Start**.

Each selected output window is written into its own subfolder named after the SGCT window, unless an [output path config](#output-path-configs) sets another folder for it.

## Output path configs

By default every output is written to `<Directory>/<window>/<Base name>.<ext>`. An **output path config** sets, per SGCT window, the exact folder its files are stored in and a suffix added to the file name. Use it to put outputs on different drives, to put several outputs in one folder, or to give outputs different file names.

An output path config is a JSON file, kept in `data/output-paths`:

```json
{
  "version": 1,
  "outputs": [
    { "window": "GUI", "directory": "D:/Previews", "suffix": "_preview" },
    { "windows": [ "Node1", "Node2" ], "directory": "nodes" }
  ]
}
```

| Field | Meaning |
| --- | --- |
| `window` / `windows` | The SGCT window name, or a list of names that share the entry. |
| `directory` | The exact folder the files are stored in. No folder named after the window is added, so include it yourself if you want one, for example `D:/Show/GUI`. A relative folder is relative to the output **Directory**; `"."` stores the files directly in it. Leave it out to keep `<Directory>/<window>`. |
| `suffix` | Added to the base name before the file ending: `<Base name><suffix>.<ext>`. Image outputs then add the frame number: `<Base name><suffix>_000001.png`. It cannot contain `\ / : * ? " < > \|`. |
| `metadata` | Optional container metadata written into the movie file, as name/value pairs: `"metadata": { "title": "Front", "comment": "{frames} frames" }`. `{frames}` in a value is replaced with the number of frames the output contains. Use it for players that read tags from the file. The **Output path config editor** keeps these tags when it saves, but does not edit them. |

Windows the file does not list keep the default path. Choose the file with **Output paths** in the **Output** panel (or **File > Choose Output Path Config…**). An arrow (↗) in the **Outputs** list marks the windows it sets; hover an output to see the file it is written to. A status message names any window in the file that the current SGCT config does not have.

To build a file without editing JSON, open **File > Edit Output Path Config…** or click the edit button next to **Output paths**. The editor lists every window of the current SGCT config with a folder, a suffix and the resulting file. **Same folder for all…** sets one folder for every window and **Output names as suffixes** sets every suffix to `_<window>`. **Save** writes the file and makes it the active output path config.

If two selected outputs would write the same file, the editor marks them and **Start** stops with a message. The startup default is set under **Tools > Preferences > General**.

## Short test render

Before a full render, set a small frame range such as 10 frames and check the output. This catches wrong window selection, flipped orientation, stereo layout mistakes, and incompatible encoder choices early.

## Opening outputs

Use **File > Open Output Directory** to open the selected output directory after a render.