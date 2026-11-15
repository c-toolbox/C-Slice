---
title: 'Settings'
sidebar_label: 'Overview'
sidebar_position: 1
---

# The settings within C-Slice

C-Slice has two levels of settings. The main window controls the current slice job, while **Tools > Preferences** stores startup defaults for future jobs.

Settings guides:

- [Preferences](/settings/preferences)
- [Performance settings](/settings/performance-settings)
- [Troubleshooting](/settings/troubleshooting)

## Current job settings

Current job settings include input paths, output directory, SGCT configuration, selected output windows, mapping mode, codec, encoder quality, and advanced thread or GPU slot counts.

These settings are reflected in the **Command preview** panel before the node process starts.

## Startup defaults

Preferences are saved in the user configuration file `C-Slice/CSLICE.conf`. Defaults include SGCT configuration paths, first file dialog locations, mapping defaults, the startup codec and frame rate, and advanced performance settings. The encoding values of each codec are saved separately in `data/codecs/codec-settings.json`.