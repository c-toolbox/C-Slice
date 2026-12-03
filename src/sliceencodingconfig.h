/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef CSLICE_SLICEENCODINGCONFIG_H
#define CSLICE_SLICEENCODINGCONFIG_H

#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

namespace CSlice {

// One named encoding in an encoding configuration. Every field is optional; a field
// that is not given falls back to the value currently set in the C-Slice UI.
struct EncodingProfile {
    QString name;
    std::optional<QString> codec;
    std::optional<QString> container;      // ".mp4", ".mkv", ...
    std::optional<QString> preset;
    std::optional<QString> tune;           // libx264/libx265 tune or NVENC tune, depending on codec
    std::optional<QString> profile;        // ProRes profile, APV chroma format or HAP format
    std::optional<QString> tileWidth;       // APV tile width in pixels, or "auto"
    std::optional<int> maxBitrateMBps;     // APV frame size cap in MB/s, 0 for none
    std::optional<QString> parameterFile;  // empty string clears the UI parameter file
    std::optional<int> quality;            // CRF, CQ, QScale or QP, depending on codec (see qualityRangeForCodec)
    std::optional<int> bitDepth;
    std::optional<bool> nvencHardwareFrames;
    std::optional<bool> useOnlyIframes;
    std::optional<double> gopSizeSeconds;
};

// Per-codec rules, keyed by the codec names used in the UI ("H264", "ProRes", "APV", ...).

struct QualityRange {
    int min = 0;
    int max = 51;
    bool contains(int value) const { return value >= min && value <= max; }
    int clamp(int value) const { return value < min ? min : (value > max ? max : value); }
};

// Valid range of the "quality" value (CRF, CQ, QScale or QP) for the codec.
QualityRange qualityRangeForCodec(const QString &codec);

// Valid "profile" values for the codec, the default first. Empty when the codec has none:
// ProRes: hq, proxy, lt, standard, 4444, 4444xq; APV: 422, 444 (chroma format, combined
// with the bit depth into APV profile 422-10, 444-12, ...); HAP: hap, hap_alpha, hap_q.
QStringList codecProfilesForCodec(const QString &codec);

// Returns profile when it is valid for the codec, otherwise the codec's default profile
// (empty when the codec has no profiles).
QString resolvedCodecProfile(const QString &codec, const QString &profile);

// Valid APV tile widths in pixels for the codec, "auto" (the whole tile size chosen from
// the output resolution for fast Vulkan decoding) first. Empty when the codec has no tile
// setting. The encoder picks the tile height for the output resolution (see SliceEncoder).
// Software APV takes 64 to 2048 (below 256 with an UNCONST profile, which needs the
// patched FFmpeg); APV Vulkan takes 64 to 512.
QStringList tileWidthsForCodec(const QString &codec);

// Returns tileWidth when it is valid for the codec, otherwise "auto" (empty when the codec
// has no tile setting).
QString resolvedTileWidth(const QString &codec, const QString &tileWidth);

// True when the codec takes a frame size cap (software APV): frames larger than the data
// rate in MB/s (1,000,000 bytes) at the output frame rate are encoded again at a higher QP.
bool hasMaxBitrateForCodec(const QString &codec);
constexpr int maxBitrateLimitMBps = 100000;

// maxBitrateMBps within 0..maxBitrateLimitMBps, or 0 when the codec takes no cap.
int resolvedMaxBitrate(const QString &codec, int maxBitrateMBps);

// Encoding bit depths the codec supports, the default first. Empty when the bit depth
// is fixed by the codec.
QList<int> bitDepthsForCodec(const QString &codec);

// Returns bitDepth when the codec supports it, otherwise the nearest supported depth.
int resolvedBitDepth(const QString &codec, int bitDepth);

// True for codecs where every frame is a keyframe, so GOP settings do not apply.
bool isIntraOnlyCodec(const QString &codec);

// Encoding configuration: a JSON file, similar to an SGCT configuration, that lists named
// encodings and pairs them with SGCT window names.
//
// {
//   "version": 1,
//   "encodings": [ { "name": "gui", "codec": "H264", "quality": 23 }, ... ],
//   "outputs": [ { "window": "GUI", "encoding": "gui" },
//                { "windows": [ "Node1", "Node2" ], "encoding": "playback" } ],
//   "default": "playback"
// }
//
// Windows without an entry use "default" when given, otherwise the UI encoding settings.
class EncodingConfig {
public:
    static EncodingConfig load(const QString &filePath);

    bool isValid() const { return m_valid; }
    const QString &filePath() const { return m_filePath; }
    const QStringList &errors() const { return m_errors; }
    const QList<EncodingProfile> &encodings() const { return m_encodings; }
    QStringList mappedWindows() const { return m_windowEncodings.keys(); }
    const QString &defaultEncoding() const { return m_defaultEncoding; }

    // Returns the encoding used for the given SGCT window, or nullptr when the window
    // should use the UI encoding settings.
    const EncodingProfile *profileForWindow(const QString &windowName) const;
    const EncodingProfile *profileByName(const QString &name) const;

    // Resolves a parameter file path from the configuration: relative paths are tried
    // against the configuration file's directory first.
    QString resolveRelativePath(const QString &path) const;

private:
    bool m_valid = false;
    QString m_filePath;
    QStringList m_errors;
    QList<EncodingProfile> m_encodings;
    QHash<QString, QString> m_windowEncodings;
    QString m_defaultEncoding;
};

} // namespace CSlice

#endif // CSLICE_SLICEENCODINGCONFIG_H
