/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "sliceoutputpathconfig.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>

namespace CSlice {

bool OutputPathConfig::isValidSuffix(const QString &suffix)
{
    static const QString invalid = QStringLiteral("\\/:*?\"<>|");
    for (const QChar character : suffix) {
        if (invalid.contains(character) || character.unicode() < 32) {
            return false;
        }
    }
    return true;
}

OutputPathConfig OutputPathConfig::load(const QString &filePath)
{
    OutputPathConfig config;
    config.m_filePath = filePath;

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        config.m_errors << QStringLiteral("Could not read output path config: %1").arg(QDir::toNativeSeparators(filePath));
        return config;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        config.m_errors << QStringLiteral("Invalid output path config JSON (%1): %2")
            .arg(parseError.errorString(), QDir::toNativeSeparators(filePath));
        return config;
    }

    const auto mapWindow = [&config](const QString &window, const OutputPathEntry &entry) {
        if (window.isEmpty()) {
            return;
        }
        if (config.m_entries.contains(window)) {
            config.m_errors << QStringLiteral("Output path config lists window '%1' more than once; the last entry is used.").arg(window);
        }
        config.m_entries.insert(window, entry);
    };

    for (const QJsonValue &value : document.object().value(QStringLiteral("outputs")).toArray()) {
        const QJsonObject object = value.toObject();
        OutputPathEntry entry;
        entry.directory = QDir::fromNativeSeparators(object.value(QStringLiteral("directory")).toString().trimmed());
        entry.suffix = object.value(QStringLiteral("suffix")).toString();
        if (!isValidSuffix(entry.suffix)) {
            config.m_errors << QStringLiteral("Output path config: suffix '%1' contains characters that are not allowed in file names and is ignored.").arg(entry.suffix);
            entry.suffix.clear();
        }
        const QJsonValue metadata = object.value(QStringLiteral("metadata"));
        if (metadata.isObject()) {
            const QJsonObject tags = metadata.toObject();
            for (auto it = tags.constBegin(); it != tags.constEnd(); ++it) {
                const QString key = it.key().trimmed();
                if (key.isEmpty() || !it.value().isString()) {
                    config.m_errors << QStringLiteral("Output path config: metadata tag '%1' must have a name and a text value; it is ignored.").arg(it.key());
                    continue;
                }
                entry.metadata.append(qMakePair(key, it.value().toString()));
            }
        }
        else if (!metadata.isUndefined() && !metadata.isNull()) {
            config.m_errors << QStringLiteral("Output path config: 'metadata' must be an object of name/value pairs; it is ignored.");
        }
        mapWindow(object.value(QStringLiteral("window")).toString().trimmed(), entry);
        for (const QJsonValue &window : object.value(QStringLiteral("windows")).toArray()) {
            mapWindow(window.toString().trimmed(), entry);
        }
    }

    config.m_valid = true;
    return config;
}

const OutputPathEntry *OutputPathConfig::entryForWindow(const QString &windowName) const
{
    if (!m_valid) {
        return nullptr;
    }
    const auto it = m_entries.constFind(windowName);
    return it != m_entries.constEnd() ? &it.value() : nullptr;
}

} // namespace CSlice
