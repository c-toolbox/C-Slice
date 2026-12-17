/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef CSLICE_SLICEOUTPUTPATHCONFIG_H
#define CSLICE_SLICEOUTPUTPATHCONFIG_H

#include <QHash>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QList>

namespace CSlice {

// Where one SGCT window output is written. All fields are optional.
struct OutputPathEntry {
    // Exact folder the output files are stored in (no per-output subfolder is added).
    // Relative paths are relative to the output directory set in the UI. Empty keeps
    // the default <output directory>/<window>.
    QString directory;
    // Appended to the base name before the file ending: <base name><suffix>.<ext>.
    QString suffix;
    // Container metadata tags written into movie outputs, in file order. In a value,
    // "{frames}" is replaced with the number of frames the output will contain.
    QList<QPair<QString, QString>> metadata;
};

// Output path configuration: a JSON file that pairs SGCT window names with the folder
// their files are stored in, an optional file name suffix and optional container metadata.
//
// {
//   "version": 1,
//   "outputs": [ { "window": "GUI", "directory": "D:/Renders/gui", "suffix": "_gui" },
//                { "windows": [ "Node1", "Node2" ], "directory": "nodes" },
//                { "window": "ch1", "suffix": "_1",
//                  "metadata": { "title": "Front", "comment": "{frames} frames" } } ]
// }
//
// Windows without an entry are written to <output directory>/<window>/<base name>.<ext>.
class OutputPathConfig {
public:
    static OutputPathConfig load(const QString &filePath);

    bool isValid() const { return m_valid; }
    const QString &filePath() const { return m_filePath; }
    const QStringList &errors() const { return m_errors; }
    QStringList mappedWindows() const { return m_entries.keys(); }

    // Returns the entry for the given SGCT window, or nullptr when the window uses the
    // default output path.
    const OutputPathEntry *entryForWindow(const QString &windowName) const;

    // Characters that may not appear in a file name suffix.
    static bool isValidSuffix(const QString &suffix);

private:
    bool m_valid = false;
    QString m_filePath;
    QStringList m_errors;
    QHash<QString, OutputPathEntry> m_entries;
};

} // namespace CSlice

#endif // CSLICE_SLICEOUTPUTPATHCONFIG_H
