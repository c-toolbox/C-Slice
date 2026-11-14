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
    std::optional<QString> parameterFile;  // empty string clears the UI parameter file
    std::optional<int> quality;            // CRF, CQ or QScale, depending on codec
    std::optional<int> pixrate;
    std::optional<int> bitDepth;
    std::optional<bool> nvencHardwareFrames;
    std::optional<bool> useOnlyIframes;
    std::optional<double> gopSizeSeconds;
};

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
