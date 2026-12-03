/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "sliceencodingconfig.h"
#include "sliceencoder.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>

#include <algorithm>
#include <cstdlib>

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

QString normalizedCodec(QString codec)
{
    codec = codec.trimmed().toLower();
    codec.replace(QLatin1Char('_'), QLatin1Char(' '));
    codec.replace(QLatin1Char('-'), QLatin1Char(' '));
    return codec;
}

bool isApv(const QString &normalized)
{
    return normalized == QStringLiteral("apv") || normalized == QStringLiteral("apv vulkan");
}

} // namespace

QualityRange qualityRangeForCodec(const QString &codec)
{
    const QString normalized = normalizedCodec(codec);
    if (normalized == QStringLiteral("apv vulkan")) return { 0, 255 };
    if (normalized == QStringLiteral("apv")) return { 0, 63 };
    // prores_ks: 0 sizes frames from the profile, 1..64 is a fixed quantiser.
    if (normalized == QStringLiteral("prores")) return { 0, 64 };
    if (normalized == QStringLiteral("vp8") || normalized == QStringLiteral("vp9")) return { 0, 63 };
    if (normalized.startsWith(QStringLiteral("mpeg")) || normalized == QStringLiteral("jpeg")) return { 1, 31 };
    return { 0, 51 };
}

QStringList codecProfilesForCodec(const QString &codec)
{
    const QString normalized = normalizedCodec(codec);
    if (normalized == QStringLiteral("prores")) {
        return { QStringLiteral("hq"), QStringLiteral("proxy"), QStringLiteral("lt"), QStringLiteral("standard"),
                 QStringLiteral("4444"), QStringLiteral("4444xq") };
    }
    if (isApv(normalized)) {
        return { QStringLiteral("422"), QStringLiteral("444") };
    }
    if (normalized == QStringLiteral("hap")) {
        return { QStringLiteral("hap"), QStringLiteral("hap_alpha"), QStringLiteral("hap_q") };
    }
    return {};
}

QString resolvedCodecProfile(const QString &codec, const QString &profile)
{
    const QStringList profiles = codecProfilesForCodec(codec);
    if (profiles.isEmpty()) {
        return QString();
    }
    const QString value = profile.trimmed().toLower();
    return profiles.contains(value) ? value : profiles.first();
}

QStringList tileWidthsForCodec(const QString &codec)
{
    const QString normalized = normalizedCodec(codec);
    if (normalized != QStringLiteral("apv") && normalized != QStringLiteral("apv vulkan")) {
        return {};
    }
    // auto picks one of the other widths for the largest output (CSlice::apvAutoTileWidth).
    QStringList widths { QStringLiteral("auto") };
    for (const int width : apvTileWidthOptions(normalized == QStringLiteral("apv vulkan"))) {
        widths << QString::number(width);
    }
    return widths;
}

QString resolvedTileWidth(const QString &codec, const QString &tileWidth)
{
    const QStringList sizes = tileWidthsForCodec(codec);
    if (sizes.isEmpty()) {
        return QString();
    }
    const QString value = tileWidth.trimmed().toLower();
    return sizes.contains(value) ? value : sizes.first();
}

bool hasMaxBitrateForCodec(const QString &codec)
{
    // apv_vulkan buffers frames, so they cannot be encoded again.
    return normalizedCodec(codec) == QStringLiteral("apv");
}

int resolvedMaxBitrate(const QString &codec, int maxBitrateMBps)
{
    return hasMaxBitrateForCodec(codec) ? std::clamp(maxBitrateMBps, 0, maxBitrateLimitMBps) : 0;
}

QList<int> bitDepthsForCodec(const QString &codec)
{
    const QString normalized = normalizedCodec(codec);
    if (isApv(normalized)) {
        return { 10, 12 };
    }
    if (normalized == QStringLiteral("h264") || normalized == QStringLiteral("h265") || normalized == QStringLiteral("hevc")
        || normalized == QStringLiteral("h264 nvenc") || normalized == QStringLiteral("h265 nvenc") || normalized == QStringLiteral("hevc nvenc")
        || normalized == QStringLiteral("ffv1")) {
        return { 8, 10 };
    }
    // ProRes is always 10-bit; the remaining codecs are 8-bit only.
    return {};
}

int resolvedBitDepth(const QString &codec, int bitDepth)
{
    const QList<int> depths = bitDepthsForCodec(codec);
    if (depths.isEmpty() || depths.contains(bitDepth)) {
        return bitDepth;
    }
    int nearest = depths.first();
    for (int depth : depths) {
        if (std::abs(depth - bitDepth) < std::abs(nearest - bitDepth)) {
            nearest = depth;
        }
    }
    return nearest;
}

bool isIntraOnlyCodec(const QString &codec)
{
    const QString normalized = normalizedCodec(codec);
    return normalized == QStringLiteral("prores") || normalized == QStringLiteral("hap") || normalized == QStringLiteral("ffv1") || isApv(normalized);
}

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
        profile.profile = optionalString(object, QStringLiteral("profile"));
        profile.tileWidth = optionalString(object, QStringLiteral("tileWidth"));
        profile.maxBitrateMBps = optionalInt(object, QStringLiteral("maxBitrateMBps"));
        profile.parameterFile = optionalString(object, QStringLiteral("parameterFile"));
        profile.quality = optionalInt(object, QStringLiteral("quality"));
        profile.bitDepth = optionalInt(object, QStringLiteral("bitDepth"));
        profile.nvencHardwareFrames = optionalBool(object, QStringLiteral("nvencHardwareFrames"));
        profile.useOnlyIframes = optionalBool(object, QStringLiteral("useOnlyIframes"));
        profile.gopSizeSeconds = optionalDouble(object, QStringLiteral("gopSizeSeconds"));

        // Values that do not fit the encoding's codec are reported here. Encodings without
        // a codec use the UI codec, so their values are only adjusted when resolved.
        if (profile.codec && !profile.codec->isEmpty()) {
            const QString &codec = *profile.codec;
            const QualityRange range = qualityRangeForCodec(codec);
            if (profile.quality && !range.contains(*profile.quality)) {
                config.m_errors << QStringLiteral("Encoding '%1': quality %2 is outside %3..%4 for %5; %6 is used.")
                    .arg(profile.name).arg(*profile.quality).arg(range.min).arg(range.max).arg(codec).arg(range.clamp(*profile.quality));
            }
            if (profile.profile && !profile.profile->isEmpty()) {
                const QStringList profiles = codecProfilesForCodec(codec);
                if (profiles.isEmpty()) {
                    config.m_errors << QStringLiteral("Encoding '%1': %2 has no profiles; profile '%3' is ignored.")
                        .arg(profile.name, codec, *profile.profile);
                }
                else if (!profiles.contains(profile.profile->toLower())) {
                    config.m_errors << QStringLiteral("Encoding '%1': profile '%2' is not valid for %3 (%4); '%5' is used.")
                        .arg(profile.name, *profile.profile, codec, profiles.join(QStringLiteral(", ")), profiles.first());
                }
            }
            if (profile.tileWidth && !profile.tileWidth->isEmpty()) {
                const QStringList sizes = tileWidthsForCodec(codec);
                if (sizes.isEmpty()) {
                    config.m_errors << QStringLiteral("Encoding '%1': %2 has no tile width setting; tileWidth '%3' is ignored.")
                        .arg(profile.name, codec, *profile.tileWidth);
                }
                else if (!sizes.contains(profile.tileWidth->toLower())) {
                    config.m_errors << QStringLiteral("Encoding '%1': tileWidth '%2' is not valid for %3 (%4); '%5' is used.")
                        .arg(profile.name, *profile.tileWidth, codec, sizes.join(QStringLiteral(", ")), sizes.first());
                }
            }
            if (profile.maxBitrateMBps && *profile.maxBitrateMBps != 0) {
                if (!hasMaxBitrateForCodec(codec)) {
                    config.m_errors << QStringLiteral("Encoding '%1': %2 has no frame size cap; maxBitrateMBps %3 is ignored.")
                        .arg(profile.name, codec).arg(*profile.maxBitrateMBps);
                }
                else if (*profile.maxBitrateMBps < 0 || *profile.maxBitrateMBps > maxBitrateLimitMBps) {
                    config.m_errors << QStringLiteral("Encoding '%1': maxBitrateMBps %2 is outside 0..%3; %4 is used.")
                        .arg(profile.name).arg(*profile.maxBitrateMBps).arg(maxBitrateLimitMBps)
                        .arg(resolvedMaxBitrate(codec, *profile.maxBitrateMBps));
                }
            }
            if (profile.bitDepth) {
                const QList<int> depths = bitDepthsForCodec(codec);
                if (!depths.isEmpty() && !depths.contains(*profile.bitDepth)) {
                    config.m_errors << QStringLiteral("Encoding '%1': %2-bit is not supported by %3; %4-bit is used.")
                        .arg(profile.name).arg(*profile.bitDepth).arg(codec).arg(resolvedBitDepth(codec, *profile.bitDepth));
                }
            }
        }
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
