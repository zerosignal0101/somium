#pragma once

#include "metadata/filemetadata.h"

#include <QPromise>

namespace somium {

enum class MetadataScope { FullFile, VisibleColumns, Technical, Custom };

struct MetadataExport
{
    QString text;
    QString error;
    QString destination;
    QString format;
    int rows = 0;
    int columns = 0;
};

QString metadataFormatName(MetadataFormat format);
QString metadataFormatSuffix(MetadataFormat format);
QString validateMetadataTemplate(const QString &pattern);
MetadataExport formatMetadata(const QList<QList<MetadataField>> &table, MetadataFormat format, bool header,
                              bool singleRecord = false, const QString &pattern = {});
void exportMetadata(QPromise<MetadataExport> &promise, const QList<AudioFile> &files, MetadataFormat format,
                    MetadataScope scope, const QStringList &columns, bool header, const Preferences &preferences,
                    const QString &language, const QString &destination,
                    const QList<QList<MetadataField>> &cachedFields = {}, const QString &pattern = {});

} // namespace somium
