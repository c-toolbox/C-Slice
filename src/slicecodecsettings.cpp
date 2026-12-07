/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "slicecodecsettings.h"

#include "sliceencodingconfig.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSaveFile>

#include <algorithm>

namespace CSlice {

namespace {

QString normalizedCodec(QString codec)
{
    codec = codec.trimmed().toLower();
    codec.replace(QLatin1Char('_'), QLatin1Char(' '));
    codec.replace(QLatin1Char('-'), QLatin1Char(' '));
    if (codec == QStringLiteral("hevc")) return QStringLiteral("h265");
    if (codec == QStringLiteral("hevc nvenc")) return QStringLiteral("h265 nvenc");
    return codec;
}

// The name in knownCodecs() for the codec, or the trimmed name when it is unknown.
QString canonicalCodec(const QString &codec)
{
    const QString normalized = normalizedCodec(codec);
    for (const QString &known : knownCodecs()) {
        if (normalizedCodec(known) == normalized) {
            return known;
        }
    }
    return codec.trimmed();
}

bool isMovieCodec(const QString &normalized)
{
    return normalized != QStringLiteral("png") && normalized != QStringLiteral("jpeg") && normalized != QStringLiteral("tga");
}

} // namespace

QStringList knownCodecs()
{
    return { QStringLiteral("MPEG-1"), QStringLiteral("MPEG-2"), QStringLiteral("MPEG-4"),
             QStringLiteral("H264"), QStringLiteral("H265"), QStringLiteral("H264 NVENC"), QStringLiteral("H265 NVENC"),
             QStringLiteral("VP8"), QStringLiteral("VP9"), QStringLiteral("Hap"), QStringLiteral("ProRes"), QStringLiteral("FFV1"),
             QStringLiteral("APV"), QStringLiteral("APV Vulkan"),
             QStringLiteral("PNG"), QStringLiteral("JPEG"), QStringLiteral("TGA") };
}

bool codecSettingsIsNvenc(const QString &codec)
{
    const QString normalized = normalizedCodec(codec);
    return normalized == QStringLiteral("h264 nvenc") || normalized == QStringLiteral("h265 nvenc");
}

bool codecSettingsHasPreset(const QString &codec)
{
    const QString normalized = normalizedCodec(codec);
    // apv_vulkan has no speed presets; liboapv does.
    return normalized == QStringLiteral("h264") || normalized == QStringLiteral("h265") || normalized == QStringLiteral("apv")
        || codecSettingsIsNvenc(codec);
}

bool codecSettingsHasTune(const QString &codec)
{
    const QString normalized = normalizedCodec(codec);
    return normalized == QStringLiteral("h264") || normalized == QStringLiteral("h265") || codecSettingsIsNvenc(codec);
}

bool codecSettingsHasQuality(const QString &codec)
{
    const QString normalized = normalizedCodec(codec);
    return normalized != QStringLiteral("hap") && normalized != QStringLiteral("ffv1")
        && normalized != QStringLiteral("png") && normalized != QStringLiteral("tga");
}

bool codecSettingsHasGop(const QString &codec)
{
    return isMovieCodec(normalizedCodec(codec)) && !isIntraOnlyCodec(codec);
}

bool codecSettingsHasParameterFile(const QString &codec)
{
    return isMovieCodec(normalizedCodec(codec));
}

CodecSettings CodecSettingsStore::builtInDefaults(const QString &codec)
{
    const QString normalized = normalizedCodec(codec);
    CodecSettings settings;

    if (normalized == QStringLiteral("h264") || normalized == QStringLiteral("h265")) {
        // The long-standing C-Slice defaults for the software H.264/H.265 encoders.
        settings.preset = QStringLiteral("ultrafast");
        settings.tune = QStringLiteral("fastdecode");
        settings.quality = 28;
        settings.bitDepth = 10;
        settings.gopSizeSeconds = 1.0;
    }
    else if (codecSettingsIsNvenc(codec)) {
        settings.preset = QStringLiteral("High quality (P6)");
        settings.tune = QStringLiteral("High quality");
        settings.quality = 26;
        settings.bitDepth = 10;
        settings.gopSizeSeconds = 1.0;
    }
    else if (normalized.startsWith(QStringLiteral("mpeg"))) {
        // qscale 1..31; 2..5 is high quality for MPEG-1/2/4.
        settings.quality = 4;
        settings.gopSizeSeconds = 0.5;
    }
    else if (normalized == QStringLiteral("vp8")) {
        settings.quality = 10;
        settings.gopSizeSeconds = 1.0;
    }
    else if (normalized == QStringLiteral("vp9")) {
        settings.quality = 24;
        settings.gopSizeSeconds = 1.0;
    }
    else if (normalized == QStringLiteral("hap")) {
        settings.profile = QStringLiteral("hap");
        // 12 chunks per frame lets the decoder decompress each frame on several threads.
        settings.parameterFile = QStringLiteral("parameters/hap.json");
    }
    else if (normalized == QStringLiteral("prores")) {
        settings.profile = QStringLiteral("standard");
        settings.quality = 0;
        settings.notes = QStringLiteral(
            "Real-time 8K 60 fps playback. ProRes 422 (standard) is visually lossless for delivery at about two "
            "thirds of the HQ data rate (about 3.3 Gbit/s instead of 5 Gbit/s at 8K60), which keeps disk and decoder "
            "load within real-time limits. Quality 0 lets prores_ks size every frame from the profile, giving a "
            "steady data rate; 1..64 is a fixed quantiser instead. 4:2:2 decodes faster than the 4444 profiles.");
    }
    else if (normalized == QStringLiteral("ffv1")) {
        settings.bitDepth = 10;
    }
    else if (normalized == QStringLiteral("apv") || normalized == QStringLiteral("apv vulkan")) {
        if (normalized == QStringLiteral("apv")) {
            // The preset only changes encoding effort; the decoding cost is the same.
            settings.preset = QStringLiteral("fast");
            // Keeps busy scenes within the disk bandwidth of the playback machines.
            settings.maxBitrateMBps = 400;
        }
        settings.profile = QStringLiteral("422");
        settings.bitDepth = 10;
        settings.tileWidth = QStringLiteral("128");
        settings.quality = 32;
        settings.notes = QStringLiteral(
            "Real-time 8K 60 fps GPU decoding (FFmpeg Vulkan APV decoder) at a small file size without visible loss. "
            "422-10 is the lightest APV profile to decode; 12-bit and 4:4:4 add data and decoder work without a visible "
            "gain for display output. 128-pixel wide tiles give many tiles for parallel decoding by the Vulkan decoder; "
            "tiles narrower than 256 need the patched FFmpeg and are outside the APV standard (choose auto to stay within it). "
            "The fast preset keeps software encoding quick; slower presets give slightly smaller files and decode the same. "
            "The 400 MB/s max data rate (software APV) encodes frames over it again at a higher QP, to stay within the disk "
            "bandwidth. QP 32 (the OpenAPV default) gives small files with very little visible loss; lower it "
            "(e.g. 28) for critical content such as dark gradients, at the cost of larger files and more decoding work.");
    }
    else if (normalized == QStringLiteral("jpeg")) {
        settings.quality = 2;
    }

    if (!codecSettingsHasGop(codec)) {
        settings.gopSizeSeconds = 1.0;
        settings.useOnlyIframes = false;
    }
    return settings;
}

CodecSettings CodecSettingsStore::fromJson(const QString &codec, const QJsonObject &object)
{
    CodecSettings settings = builtInDefaults(codec);
    const auto readString = [&object](const QString &key, QString &target) {
        const QJsonValue value = object.value(key);
        if (value.isString()) target = value.toString().trimmed();
    };

    if (codecSettingsHasPreset(codec)) readString(QStringLiteral("preset"), settings.preset);
    if (codecSettingsHasTune(codec)) readString(QStringLiteral("tune"), settings.tune);
    if (!codecProfilesForCodec(codec).isEmpty()) {
        readString(QStringLiteral("profile"), settings.profile);
        settings.profile = resolvedCodecProfile(codec, settings.profile);
    }
    if (!tileWidthsForCodec(codec).isEmpty()) {
        readString(QStringLiteral("tileWidth"), settings.tileWidth);
        settings.tileWidth = resolvedTileWidth(codec, settings.tileWidth);
    }
    if (codecSettingsHasParameterFile(codec)) readString(QStringLiteral("parameterFile"), settings.parameterFile);
    readString(QStringLiteral("notes"), settings.notes);

    if (codecSettingsHasQuality(codec) && object.value(QStringLiteral("quality")).isDouble()) {
        settings.quality = qualityRangeForCodec(codec).clamp(object.value(QStringLiteral("quality")).toInt());
    }
    if (hasMaxBitrateForCodec(codec) && object.value(QStringLiteral("maxBitrateMBps")).isDouble()) {
        settings.maxBitrateMBps = resolvedMaxBitrate(codec, object.value(QStringLiteral("maxBitrateMBps")).toInt());
    }
    if (!bitDepthsForCodec(codec).isEmpty() && object.value(QStringLiteral("bitDepth")).isDouble()) {
        settings.bitDepth = resolvedBitDepth(codec, object.value(QStringLiteral("bitDepth")).toInt());
    }
    if (codecSettingsIsNvenc(codec) && object.value(QStringLiteral("nvencHardwareFrames")).isBool()) {
        settings.nvencHardwareFrames = object.value(QStringLiteral("nvencHardwareFrames")).toBool();
    }
    if (codecSettingsHasGop(codec)) {
        if (object.value(QStringLiteral("useOnlyIframes")).isBool()) {
            settings.useOnlyIframes = object.value(QStringLiteral("useOnlyIframes")).toBool();
        }
        if (object.value(QStringLiteral("gopSizeSeconds")).isDouble()) {
            settings.gopSizeSeconds = std::clamp(object.value(QStringLiteral("gopSizeSeconds")).toDouble(), 0.1, 10.0);
        }
    }
    return settings;
}

QJsonObject CodecSettingsStore::toJson(const QString &codec, const CodecSettings &settings)
{
    QJsonObject object;
    if (codecSettingsHasPreset(codec)) object.insert(QStringLiteral("preset"), settings.preset);
    if (codecSettingsHasTune(codec)) object.insert(QStringLiteral("tune"), settings.tune);
    if (codecSettingsHasQuality(codec) && settings.quality >= 0) {
        object.insert(QStringLiteral("quality"), qualityRangeForCodec(codec).clamp(settings.quality));
    }
    if (hasMaxBitrateForCodec(codec)) {
        object.insert(QStringLiteral("maxBitrateMBps"), resolvedMaxBitrate(codec, settings.maxBitrateMBps));
    }
    if (!codecProfilesForCodec(codec).isEmpty()) {
        object.insert(QStringLiteral("profile"), resolvedCodecProfile(codec, settings.profile));
    }
    if (!tileWidthsForCodec(codec).isEmpty()) {
        object.insert(QStringLiteral("tileWidth"), resolvedTileWidth(codec, settings.tileWidth));
    }
    if (!bitDepthsForCodec(codec).isEmpty()) {
        object.insert(QStringLiteral("bitDepth"), resolvedBitDepth(codec, settings.bitDepth > 0 ? settings.bitDepth : 10));
    }
    if (codecSettingsIsNvenc(codec)) object.insert(QStringLiteral("nvencHardwareFrames"), settings.nvencHardwareFrames);
    if (codecSettingsHasGop(codec)) {
        object.insert(QStringLiteral("gopSizeSeconds"), settings.gopSizeSeconds);
        object.insert(QStringLiteral("useOnlyIframes"), settings.useOnlyIframes);
    }
    if (codecSettingsHasParameterFile(codec)) object.insert(QStringLiteral("parameterFile"), settings.parameterFile);
    if (!settings.notes.isEmpty()) object.insert(QStringLiteral("notes"), settings.notes);
    return object;
}

QVariantMap CodecSettingsStore::toVariantMap(const QString &codec, const CodecSettings &settings)
{
    return toJson(codec, settings).toVariantMap();
}

CodecSettings CodecSettingsStore::fromVariantMap(const QString &codec, const QVariantMap &values)
{
    return fromJson(codec, QJsonObject::fromVariantMap(values));
}

bool CodecSettingsStore::load(const QString &filePath, QString *error)
{
    m_settings.clear();
    QFile file(filePath);
    if (!file.exists()) {
        if (error) *error = QStringLiteral("Codec settings file not found: %1; built-in defaults are used.").arg(QDir::toNativeSeparators(filePath));
        return false;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("Could not read codec settings: %1").arg(QDir::toNativeSeparators(filePath));
        return false;
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (error) {
            *error = QStringLiteral("Invalid codec settings JSON (%1): %2; built-in defaults are used.")
                .arg(parseError.errorString(), QDir::toNativeSeparators(filePath));
        }
        return false;
    }
    const QJsonObject codecs = document.object().value(QStringLiteral("codecs")).toObject();
    for (auto it = codecs.constBegin(); it != codecs.constEnd(); ++it) {
        const QString codec = canonicalCodec(it.key());
        if (it.value().isObject()) {
            m_settings.insert(codec, fromJson(codec, it.value().toObject()));
        }
    }
    return true;
}

bool CodecSettingsStore::save(const QString &filePath, QString *error) const
{
    QJsonObject codecs;
    for (const QString &codec : knownCodecs()) {
        codecs.insert(codec, toJson(codec, settingsFor(codec)));
    }
    // Codecs that are not known to this version are kept as they were stored.
    for (auto it = m_settings.constBegin(); it != m_settings.constEnd(); ++it) {
        if (!codecs.contains(it.key())) {
            codecs.insert(it.key(), toJson(it.key(), it.value()));
        }
    }
    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("codecs"), codecs);

    QDir().mkpath(QFileInfo(filePath).absolutePath());
    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly)
        || file.write(QJsonDocument(root).toJson(QJsonDocument::Indented)) < 0
        || !file.commit()) {
        if (error) *error = QStringLiteral("Failed to save codec settings: %1").arg(QDir::toNativeSeparators(filePath));
        return false;
    }
    return true;
}

void CodecSettingsStore::resetToDefaults()
{
    m_settings.clear();
}

CodecSettings CodecSettingsStore::settingsFor(const QString &codec) const
{
    const QString name = canonicalCodec(codec);
    const auto it = m_settings.constFind(name);
    return it != m_settings.constEnd() ? it.value() : builtInDefaults(name);
}

void CodecSettingsStore::setSettingsFor(const QString &codec, const CodecSettings &settings)
{
    const QString name = canonicalCodec(codec);
    if (name.isEmpty()) {
        return;
    }
    // Round trip through JSON so values that do not apply to the codec are dropped.
    m_settings.insert(name, fromJson(name, toJson(name, settings)));
}

QVariantMap CodecSettingsStore::toVariantMap() const
{
    QVariantMap result;
    for (const QString &codec : knownCodecs()) {
        result.insert(codec, toVariantMap(codec, settingsFor(codec)));
    }
    return result;
}

QVariantMap CodecSettingsStore::defaultsVariantMap()
{
    QVariantMap result;
    for (const QString &codec : knownCodecs()) {
        result.insert(codec, toVariantMap(codec, builtInDefaults(codec)));
    }
    return result;
}

void CodecSettingsStore::setFromVariantMap(const QVariantMap &values)
{
    for (auto it = values.constBegin(); it != values.constEnd(); ++it) {
        const QString codec = canonicalCodec(it.key());
        m_settings.insert(codec, fromVariantMap(codec, it.value().toMap()));
    }
}

} // namespace CSlice
