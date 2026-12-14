/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef PATHSTRINGS_H
#define PATHSTRINGS_H

#include <QString>

#include <filesystem>
#include <string>

// Conversions between std::filesystem::path and text that keep every character of a
// file name, such as å, ä and ö. On Windows, path::string() converts to the process
// code page: it loses (or throws on) characters outside it, and FFmpeg and mpv expect
// UTF-8 instead. Use these helpers rather than path::string() and QString::fromStdString().
namespace CSlice {

// UTF-8 text of a path: for FFmpeg, mpv, log lines and error messages.
inline std::string pathToUtf8(const std::filesystem::path &path)
{
    const std::u8string text = path.u8string();
    return std::string(reinterpret_cast<const char *>(text.data()), text.size());
}

inline QString pathToQString(const std::filesystem::path &path)
{
#ifdef _WIN32
    return QString::fromStdWString(path.wstring());
#else
    return QString::fromStdString(path.string());
#endif
}

inline std::filesystem::path pathFromQString(const QString &path)
{
#ifdef _WIN32
    return std::filesystem::path(path.toStdWString());
#else
    return std::filesystem::path(path.toStdString());
#endif
}

} // namespace CSlice

#endif // PATHSTRINGS_H
