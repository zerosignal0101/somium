#pragma once

#include "audio/clippreset.h"

#include <QDir>
#include <QJsonObject>

#include <array>

namespace somium {

enum class BatchOperation { Copy, Move };
enum class BatchFormat { Original, Wave };

struct BatchTarget
{
    QString name;
    QString directory;
    QString naming = QStringLiteral("{name}");
    BatchOperation operation = BatchOperation::Copy;
    BatchFormat format = BatchFormat::Original;
    ClipPreset preset;
    bool clipboard = false;
};

inline ClipPreset readClipPreset(const QJsonObject &object)
{
    ClipPreset preset;
    const auto encoding = object.value(QStringLiteral("encoding")).toString();
    if (encoding == u"pcm16")
        preset.encoding = ClipEncoding::Pcm16;
    else if (encoding == u"float32")
        preset.encoding = ClipEncoding::Float32;
    const auto channels = object.value(QStringLiteral("channels")).toString();
    if (channels == u"mono")
        preset.channels = ClipChannels::Mono;
    else if (channels == u"stereo")
        preset.channels = ClipChannels::Stereo;
    const auto rate = object.value(QStringLiteral("sample_rate")).toInt();
    preset.sampleRate = rate >= 1000 && rate <= 768000 ? rate : 0;
    preset.retainMetadata = object.value(QStringLiteral("retain_metadata")).toBool();
    return preset;
}

inline QJsonObject writeClipPreset(ClipPreset preset)
{
    constexpr std::array encodings{"pcm16", "pcm24", "float32"};
    constexpr std::array channels{"source", "mono", "stereo"};
    return {
        {QStringLiteral("encoding"), QString::fromLatin1(encodings.at(size_t(preset.encoding)))},
        {QStringLiteral("channels"), QString::fromLatin1(channels.at(size_t(preset.channels)))},
        {QStringLiteral("sample_rate"), preset.sampleRate},
        {QStringLiteral("retain_metadata"), preset.retainMetadata},
    };
}

inline BatchTarget readBatchTarget(const QJsonObject &object)
{
    BatchTarget target;
    target.name = object.value(QStringLiteral("name")).toString().trimmed().left(200);
    const auto directory = object.value(QStringLiteral("directory")).toString();
    if (QDir::isAbsolutePath(directory))
        target.directory = QDir::cleanPath(directory);
    target.naming = object.value(QStringLiteral("naming")).toString(target.naming).left(250);
    if (object.value(QStringLiteral("operation")).toString() == u"move")
        target.operation = BatchOperation::Move;
    if (object.value(QStringLiteral("format")).toString() == u"wav")
        target.format = BatchFormat::Wave;
    target.preset = readClipPreset(object.value(QStringLiteral("preset")).toObject());
    target.clipboard = object.value(QStringLiteral("clipboard")).toBool();
    return target;
}

inline QJsonObject writeBatchTarget(const BatchTarget &target)
{
    return {
        {QStringLiteral("name"), target.name},
        {QStringLiteral("directory"), target.directory},
        {QStringLiteral("naming"), target.naming},
        {QStringLiteral("operation"), target.operation == BatchOperation::Move ? QStringLiteral("move") : QStringLiteral("copy")},
        {QStringLiteral("format"), target.format == BatchFormat::Wave ? QStringLiteral("wav") : QStringLiteral("original")},
        {QStringLiteral("preset"), writeClipPreset(target.preset)},
        {QStringLiteral("clipboard"), target.clipboard},
    };
}

} // namespace somium
