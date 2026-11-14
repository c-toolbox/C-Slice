/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "sliceencodingconfig.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>

namespace CSlice {

namespace {

std::optional<QString> optionalString(const QJsonObject &object, const QString &key)
{
    const QJsonValue value = object.value(key);
    if (!value.isString()) {
        return std::nullopt;
    }
    return value.toString().trimmed();
}

std::optional<int> optionalInt(const QJsonObject &object, const QString &key)
{
    const QJsonValue value = object.value(key);
    if (!value.isDouble()) {
        return std::nullopt;
    }
    return value.toInt();
}

std::optional<double> optionalDouble(const QJsonObject &object, const QString &key)
{
    const QJsonValue value = object.value(key);
    if (!value.isDouble()) {
        return std::nullopt;
    }
    return value.toDouble();
}

std::optional<bool> optionalBool(const QJsonObject &object, const QString &key)
{
    const QJsonValue value = object.value(key);
    if (!value.isBool()) {
        return std::nullopt;
    }
    return value.toBool();
}

} // namespace

EncodingConfig EncodingConfig::load(const QString &filePath)
{
    EncodingConfig config;
    config.m_filePath = filePath;

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        config.m_errors << QStringLiteral("Could not read encoding config: %1").arg(QDir::toNativeSeparators(filePath));
        return config;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        config.m_errors << QStringLiteral("Invalid encoding config JSON (%1): %2")
            .arg(parseError.errorString(), QDir::toNativeSeparators(filePath));
        return config;
    }

    const QJsonObject root = document.object();
    for (const QJsonValue &value : root.value(QStringLiteral("encodings")).toArray()) {
        const QJsonObject object = value.toObject();
        EncodingProfile profile;
        profile.name = object.value(QStringLiteral("name")).toString().trimmed();
        if (profile.name.isEmpty()) {
            config.m_errors << QStringLiteral("Encoding without a name is ignored.");
            continue;
        }
        if (config.profileByName(profile.name)) {
            config.m_errors << QStringLiteral("Duplicate encoding name '%1' is ignored.").arg(profile.name);
            continue;
        }
        profile.codec = optionalString(object, QStringLiteral("codec"));
        profile.container = optionalString(object, QStringLiteral("container"));
        if (profile.container && !profile.container->isEmpty() && !profile.container->startsWith(QLatin1Char('.'))) {
            profile.container = QStringLiteral(".") + *profile.container;
        }
        profile.preset = optionalString(object, QStringLiteral("preset"));
        profile.tune = optionalString(object, QStringLiteral("tune"));
        profile.parameterFile = optionalString(object, QStringLiteral("parameterFile"));
        profile.quality = optionalInt(object, QStringLiteral("quality"));
        profile.pixrate = optionalInt(object, QStringLiteral("pixrate"));
        profile.bitDepth = optionalInt(object, QStringLiteral("bitDepth"));
        profile.nvencHardwareFrames = optionalBool(object, QStringLiteral("nvencHardwareFrames"));
        profile.useOnlyIframes = optionalBool(object, QStringLiteral("useOnlyIframes"));
        profile.gopSizeSeconds = optionalDouble(object, QStringLiteral("gopSizeSeconds"));
        config.m_encodings << profile;
    }

    const auto mapWindow = [&config](const QString &window, const QString &encoding) {
        if (window.isEmpty()) {
            return;
        }
        if (!config.profileByName(encoding)) {
            config.m_errors << QStringLiteral("Window '%1' references unknown encoding '%2'.").arg(window, encoding);
            return;
        }
        config.m_windowEncodings.insert(window, encoding);
    };

    for (const QJsonValue &value : root.value(QStringLiteral("outputs")).toArray()) {
        const QJsonObject object = value.toObject();
        const QString encoding = object.value(QStringLiteral("encoding")).toString().trimmed();
        mapWindow(object.value(QStringLiteral("window")).toString().trimmed(), encoding);
        for (const QJsonValue &window : object.value(QStringLiteral("windows")).toArray()) {
            mapWindow(window.toString().trimmed(), encoding);
        }
    }

    config.m_defaultEncoding = root.value(QStringLiteral("default")).toString().trimmed();
    if (!config.m_defaultEncoding.isEmpty() && !config.profileByName(config.m_defaultEncoding)) {
        config.m_errors << QStringLiteral("Default encoding '%1' is not defined.").arg(config.m_defaultEncoding);
        config.m_defaultEncoding.clear();
    }

    config.m_valid = true;
    return config;
}

const EncodingProfile *EncodingConfig::profileByName(const QString &name) const
{
    for (const EncodingProfile &profile : m_encodings) {
        if (profile.name == name) {
            return &profile;
        }
    }
    return nullptr;
}

const EncodingProfile *EncodingConfig::profileForWindow(const QString &windowName) const
{
    if (!m_valid) {
        return nullptr;
    }
    const auto it = m_windowEncodings.constFind(windowName);
    if (it != m_windowEncodings.constEnd()) {
        return profileByName(it.value());
    }
    return m_defaultEncoding.isEmpty() ? nullptr : profileByName(m_defaultEncoding);
}

QString EncodingConfig::resolveRelativePath(const QString &path) const
{
    const QString trimmed = QDir::fromNativeSeparators(path.trimmed());
    if (trimmed.isEmpty() || QDir::isAbsolutePath(trimmed)) {
        return trimmed;
    }
    const QString candidate = QDir::cleanPath(QFileInfo(m_filePath).absoluteDir().filePath(trimmed));
    return QFileInfo::exists(candidate) ? candidate : QString();
}

} // namespace CSlice
