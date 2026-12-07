/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef CSLICE_SLICECODECSETTINGS_H
#define CSLICE_SLICECODECSETTINGS_H

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>

namespace CSlice {

// Startup encoding values of one codec. A codec is given these values when C-Slice
// starts with it, and when it is picked in the Encoding section for the first time in a
// session. Values that do not apply to the codec are empty, negative or zero and are
// not written to the JSON file.
struct CodecSettings {
    QString preset;         // libx264/libx265, liboapv or NVENC preset
    QString tune;           // libx264/libx265 or NVENC tune
    QString profile;        // ProRes profile, APV chroma format or HAP format
    QString tileWidth;       // APV tile width in pixels, or "auto"
    QString parameterFile;  // FFmpeg parameter JSON, empty for none
    QString notes;          // free text kept in the JSON file, not used by C-Slice
    int quality = -1;       // CRF, CQ, QScale or QP (see qualityRangeForCodec); -1 for none
    int maxBitrateMBps = 0; // APV frame size cap in MB/s (see hasMaxBitrateForCodec); 0 for none
    int bitDepth = 0;       // 0 when the codec's bit depth is fixed
    bool nvencHardwareFrames = false;
    bool useOnlyIframes = false;
    double gopSizeSeconds = 1.0;
};

// What a codec's startup settings contain; the Preferences dialog shows these fields.
bool codecSettingsHasPreset(const QString &codec);
bool codecSettingsHasTune(const QString &codec);
bool codecSettingsHasQuality(const QString &codec);
bool codecSettingsHasGop(const QString &codec);
bool codecSettingsHasParameterFile(const QString &codec);
bool codecSettingsIsNvenc(const QString &codec);

// Every codec C-Slice knows, in the order of the codec lists in the UI.
QStringList knownCodecs();

// Per-codec startup settings, stored as JSON in the data directory
// (data/codecs/codec-settings.json):
//
// {
//   "version": 1,
//   "codecs": {
//     "H265": { "preset": "ultrafast", "tune": "fastdecode", "quality": 28, "bitDepth": 10,
//               "gopSizeSeconds": 1.0, "useOnlyIframes": false, "parameterFile": "" },
//     "APV":  { "preset": "fast", "profile": "422", "bitDepth": 10, "tileWidth": "128", "quality": 32,
//               "maxBitrateMBps": 400 },
//     ...
//   }
// }
//
// A codec or value missing from the file uses the built-in default.
class CodecSettingsStore {
public:
    // The built-in startup settings of a codec.
    static CodecSettings builtInDefaults(const QString &codec);

    static CodecSettings fromJson(const QString &codec, const QJsonObject &object);
    static QJsonObject toJson(const QString &codec, const CodecSettings &settings);
    static QVariantMap toVariantMap(const QString &codec, const CodecSettings &settings);
    static CodecSettings fromVariantMap(const QString &codec, const QVariantMap &values);

    // Loads the file. A missing or invalid file gives the built-in defaults; errors are
    // returned in error.
    bool load(const QString &filePath, QString *error = nullptr);
    bool save(const QString &filePath, QString *error = nullptr) const;
    void resetToDefaults();

    // The stored settings of the codec, otherwise its built-in defaults.
    CodecSettings settingsFor(const QString &codec) const;
    void setSettingsFor(const QString &codec, const CodecSettings &settings);

    // { codec: { field: value } } for every known codec.
    QVariantMap toVariantMap() const;
    static QVariantMap defaultsVariantMap();
    void setFromVariantMap(const QVariantMap &values);

private:
    QHash<QString, CodecSettings> m_settings;  // keyed by canonical codec name
};

} // namespace CSlice

#endif // CSLICE_SLICECODECSETTINGS_H
