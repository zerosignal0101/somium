#pragma once

#include "metadata/wavemetadata.h"
#include "storage/profile.h"

#include <QVariant>

#include <optional>

namespace somium {

struct MetadataField
{
    QString key;
    QString label;
    QVariant value;
    bool replaced = false;
};

struct MediaProperties
{
    QString codec;
    QString layout;
    int sampleRate = 0;
    int channels = 0;
    int bits = 0;
    qint64 durationMs = -1;
    qint64 bitrate = 0;
    std::optional<bool> lossless;
    QList<MetadataField> tags;
    QByteArray broadcastChunk;
    QList<AudioMarker> markers;
};

using ReadMediaProperties = bool (*)(const QString &, TagEncoding, const QString &, MediaProperties &);

QList<MetadataField> basicMetadata(const AudioFile &file);
MediaProperties mediaProperties(const QString &path, TagEncoding fallback, const QString &language,
                                bool retainClipMetadata = false);
QList<MetadataField> streamMetadata(const MediaProperties &properties);
QList<MetadataField> readFileMetadata(const AudioFile &file, TagEncoding fallback, const QString &language);
QString metadataText(const MetadataField &field, bool localized);
QString metadataTagKey(QString label);

} // namespace somium
