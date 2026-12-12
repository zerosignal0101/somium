#include "metadata/export.h"

#include "metadata/tagencoding.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>

#include <algorithm>

namespace somium {
namespace {

struct MetadataExportText {
    Q_DECLARE_TR_FUNCTIONS(MetadataExport)
};

QString delimitedCell(QString value, QChar separator)
{
    if (value.contains(separator) || value.contains(u'"') || value.contains(u'\r') || value.contains(u'\n')) {
        value.replace(u'"', QStringLiteral("\"\""));
        value.prepend(u'"');
        value.append(u'"');
    }
    return value;
}

QString markdownCell(QString value)
{
    value.replace(u'&', QStringLiteral("&amp;"));
    value.replace(u'<', QStringLiteral("&lt;"));
    value.replace(u'>', QStringLiteral("&gt;"));
    value.replace(u'\\', QStringLiteral("\\\\"));
    value.replace(u'|', QStringLiteral("\\|"));
    value.replace(u'`', QStringLiteral("\\`"));
    value.replace(QStringLiteral("\r\n"), QStringLiteral("<br>"));
    value.replace(u'\r', QStringLiteral("<br>"));
    value.replace(u'\n', QStringLiteral("<br>"));
    return value;
}

QString markdownRow(const QStringList &values)
{
    QStringList escaped;
    escaped.reserve(values.size());
    for (const auto &value : values)
        escaped.append(markdownCell(value));
    return QStringLiteral("| %1 |").arg(escaped.join(QStringLiteral(" | ")));
}

QJsonValue jsonValue(const MetadataField &field)
{
    if (!field.value.isValid())
        return QJsonValue::Null;
    if (field.key == QStringLiteral("duration"))
        return field.value.toLongLong() / 1000.0;
    if (field.key == QStringLiteral("modified"))
        return metadataText(field, false);
    return QJsonValue::fromVariant(field.value);
}

const MetadataField *findField(const QList<MetadataField> &row, QStringView key)
{
    for (const auto &field : row) {
        if (field.key == key)
            return &field;
    }
    return nullptr;
}

QString textValue(const QList<MetadataField> &row, QStringView key, bool localized = false)
{
    const auto *field = findField(row, key);
    return field ? metadataText(*field, localized) : QString{};
}

QList<MetadataField> selectFields(const QList<MetadataField> &source, const QStringList &keys)
{
    QList<MetadataField> row;
    row.reserve(keys.size());
    for (const auto &key : keys) {
        if (const auto *field = findField(source, key)) {
            row.append(*field);
        } else {
            const auto label = key == QStringLiteral("description") ? MetadataExportText::tr("Description")
                : key == QStringLiteral("originator") ? MetadataExportText::tr("Originator") : key;
            row.append({key, label, {}});
        }
    }
    return row;
}

struct TemplatePart
{
    QString text;
    bool field = false;
};

QString invalidTemplateMessage()
{
    return MetadataExportText::tr(
        "Enter a template of up to 8,192 characters. Use {file_name} for a field and {{ or }} for literal braces.");
}

std::optional<QList<TemplatePart>> compileTemplate(const QString &pattern)
{
    if (pattern.trimmed().isEmpty() || pattern.size() > 8192)
        return std::nullopt;
    static const QRegularExpression token(QStringLiteral(R"(\{\{|\}\}|\{([\p{L}\p{M}\p{N}_]+)\}|[{}])"));
    QList<TemplatePart> parts;
    qsizetype offset = 0;
    auto matches = token.globalMatch(pattern);
    while (matches.hasNext()) {
        const auto match = matches.next();
        if (match.capturedStart() > offset)
            parts.append({pattern.mid(offset, match.capturedStart() - offset)});
        if (match.capturedLength(1) > 0)
            parts.append({metadataTagKey(match.captured(1)), true});
        else if (match.capturedLength() == 2)
            parts.append({match.captured().left(1)});
        else
            return std::nullopt;
        offset = match.capturedEnd();
    }
    if (offset < pattern.size())
        parts.append({pattern.mid(offset)});
    return parts;
}

} // namespace

QString metadataFormatName(MetadataFormat format)
{
    switch (format) {
    case MetadataFormat::Text: return MetadataExportText::tr("Plain Text");
    case MetadataFormat::Tsv: return QStringLiteral("TSV");
    case MetadataFormat::Csv: return QStringLiteral("CSV");
    case MetadataFormat::Json: return QStringLiteral("JSON");
    case MetadataFormat::Markdown: return MetadataExportText::tr("Markdown");
    case MetadataFormat::Summary: return MetadataExportText::tr("Technical Summary");
    case MetadataFormat::Paths: return MetadataExportText::tr("Paths");
    case MetadataFormat::Names: return MetadataExportText::tr("Names Without Extensions");
    case MetadataFormat::Template: return MetadataExportText::tr("Custom Template");
    }
    return {};
}

QString metadataFormatSuffix(MetadataFormat format)
{
    switch (format) {
    case MetadataFormat::Tsv: return QStringLiteral("tsv");
    case MetadataFormat::Csv: return QStringLiteral("csv");
    case MetadataFormat::Json: return QStringLiteral("json");
    case MetadataFormat::Markdown: return QStringLiteral("md");
    default: return QStringLiteral("txt");
    }
}

QString validateMetadataTemplate(const QString &pattern)
{
    return compileTemplate(pattern) ? QString{} : invalidTemplateMessage();
}

MetadataExport formatMetadata(const QList<QList<MetadataField>> &table, MetadataFormat format, bool header, bool singleRecord,
                              const QString &pattern)
{
    MetadataExport result;
    result.format = metadataFormatName(format);
    result.rows = static_cast<int>(table.size());
    if (table.isEmpty())
        return result;
    result.columns = static_cast<int>(table.first().size());
    if (format == MetadataFormat::Json) {
        QJsonArray rows;
        for (const auto &row : table) {
            QJsonObject object;
            QHash<QString, QJsonArray> values;
            for (const auto &field : row)
                values[field.key].append(jsonValue(field));
            for (auto value = values.cbegin(); value != values.cend(); ++value)
                object.insert(value.key(), value->size() == 1 ? value->at(0) : QJsonValue(*value));
            rows.append(object);
        }
        const auto document = singleRecord ? QJsonDocument(rows.first().toObject()) : QJsonDocument(rows);
        result.text = QString::fromUtf8(document.toJson(QJsonDocument::Indented));
        return result;
    }

    QStringList lines;
    if (format == MetadataFormat::Template) {
        const auto parts = compileTemplate(pattern);
        if (!parts) {
            result.error = invalidTemplateMessage();
            return result;
        }
        QSet<QString> uniqueFields;
        for (const auto &part : *parts) {
            if (part.field)
                uniqueFields.insert(part.text);
        }
        result.columns = static_cast<int>(uniqueFields.size());
        for (const auto &row : table) {
            QString line;
            for (const auto &part : *parts)
                line += part.field ? textValue(row, part.text) : part.text;
            lines.append(std::move(line));
        }
    } else if (format == MetadataFormat::Paths || format == MetadataFormat::Names) {
        result.columns = 1;
        for (const auto &row : table) {
            const auto path = textValue(row, u"full_path");
            lines.append(format == MetadataFormat::Paths ? path : QFileInfo(path).completeBaseName());
        }
    } else if (format == MetadataFormat::Text || format == MetadataFormat::Summary) {
        for (const auto &row : table) {
            if (format == MetadataFormat::Summary) {
                QStringList summary;
                for (const auto key : {u"file_name", u"codec", u"bits", u"hz", u"ch", u"layout", u"duration", u"bitrate"}) {
                    const auto value = textValue(row, key, true);
                    if (!value.isEmpty())
                        summary.append(value);
                }
                lines.append(summary.join(QStringLiteral(" · ")));
            } else {
                for (const auto &field : row) {
                    if (field.value.isValid())
                        lines.append(field.label + QStringLiteral(": ") + metadataText(field, true));
                }
            }
        }
    } else if (format == MetadataFormat::Markdown && singleRecord) {
        lines = {markdownRow({MetadataExportText::tr("Field"), MetadataExportText::tr("Value")}),
                 markdownRow({QStringLiteral("---"), QStringLiteral("---")})};
        for (const auto &field : table.first())
            lines.append(markdownRow({field.label, metadataText(field, true)}));
    } else if (format == MetadataFormat::Markdown) {
        QStringList labels;
        for (const auto &field : table.first())
            labels.append(header ? field.label : QString{});
        lines.append(markdownRow(labels));
        lines.append(markdownRow(QStringList(labels.size(), QStringLiteral("---"))));
        for (const auto &row : table) {
            QStringList values;
            for (const auto &field : row)
                values.append(metadataText(field, false));
            lines.append(markdownRow(values));
        }
    } else {
        const auto separator = format == MetadataFormat::Csv ? u',' : u'\t';
        if (header) {
            QStringList labels;
            for (const auto &field : table.first())
                labels.append(delimitedCell(field.label, separator));
            lines.append(labels.join(separator));
        }
        for (const auto &row : table) {
            QStringList values;
            for (const auto &field : row)
                values.append(delimitedCell(metadataText(field, false), separator));
            lines.append(values.join(separator));
        }
    }
    result.text = lines.join(format == MetadataFormat::Csv ? QStringLiteral("\r\n") : QStringLiteral("\n"));
    return result;
}

void exportMetadata(QPromise<MetadataExport> &promise, const QList<AudioFile> &files, MetadataFormat format,
                    MetadataScope scope, const QStringList &columns, bool header, const Preferences &preferences,
                    const QString &language, const QString &destination,
                    const QList<QList<MetadataField>> &cachedFields, const QString &pattern)
{
    static const QStringList technicalKeys = {
        QStringLiteral("file_name"), QStringLiteral("extension"), QStringLiteral("parent"), QStringLiteral("duration"),
        QStringLiteral("codec"), QStringLiteral("hz"), QStringLiteral("bits"), QStringLiteral("ch"),
        QStringLiteral("layout"), QStringLiteral("bitrate"), QStringLiteral("lossless"), QStringLiteral("description"),
        QStringLiteral("originator"), QStringLiteral("size"), QStringLiteral("modified"), QStringLiteral("full_path"),
    };
    const bool namesOrPaths = format == MetadataFormat::Names || format == MetadataFormat::Paths;
    auto keys = scope == MetadataScope::VisibleColumns || scope == MetadataScope::Custom ? columns : technicalKeys;
    if (format == MetadataFormat::Template) {
        const auto parts = compileTemplate(pattern);
        if (!parts) {
            MetadataExport result;
            result.error = invalidTemplateMessage();
            promise.addResult(std::move(result));
            return;
        }
        keys.clear();
        for (const auto &part : *parts) {
            if (part.field && !keys.contains(part.text))
                keys.append(part.text);
        }
    }
    static const QSet<QString> basicKeys{QStringLiteral("file_name"), QStringLiteral("extension"), QStringLiteral("parent"),
        QStringLiteral("full_path"), QStringLiteral("size"), QStringLiteral("modified")};
    const bool fullRecord = scope == MetadataScope::FullFile && format != MetadataFormat::Template;
    const bool readStream = fullRecord || std::any_of(keys.cbegin(), keys.cend(), [](const QString &key) {
        return !basicKeys.contains(key);
    });
    QList<QList<MetadataField>> table;
    table.reserve(files.size());
    for (qsizetype index = 0; index < files.size(); ++index) {
        const auto &file = files.at(index);
        if (promise.isCanceled())
            return;
        if (namesOrPaths) {
            table.append(selectFields(basicMetadata(file), {QStringLiteral("full_path")}));
        } else {
            const bool hasCachedFields = readStream && index < cachedFields.size() && !cachedFields.at(index).isEmpty();
            auto fields = readStream && !file.offline && !hasCachedFields
                ? readFileMetadata(file, tagEncodingForFile(preferences, file.path), language)
                : basicMetadata(file);
            if (hasCachedFields)
                fields += cachedFields.at(index);
            if (!findField(fields, u"description")) {
                if (const auto *comment = findField(fields, u"comment"))
                    fields.append({QStringLiteral("description"), MetadataExportText::tr("Description"),
                                   comment->value, comment->replaced});
            }
            table.append(fullRecord ? std::move(fields) : selectFields(fields, keys));
        }
    }
    auto result = formatMetadata(table, format, header, scope == MetadataScope::FullFile, pattern);
    if (!destination.isEmpty() && result.error.isEmpty()) {
        result.destination = destination;
        const QFileInfo target(destination);
        QSaveFile output(destination);
        const auto bytes = result.text.toUtf8();
        if (target.isSymLink() || target.suffix().compare(metadataFormatSuffix(format), Qt::CaseInsensitive) != 0) {
            result.error = MetadataExportText::tr("Choose a regular .%1 file for this export.").arg(metadataFormatSuffix(format));
        } else if (!output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size() || !output.commit()) {
            result.error = output.errorString();
        }
        result.text.clear();
    }
    promise.addResult(std::move(result));
}

} // namespace somium
