#pragma once

#include "audio/acoustics.h"
#include "metadata/filemetadata.h"

#include <QRegularExpression>
#include <QHash>
#include <QStringList>
#include <QtTypes>

namespace somium {

struct SearchFile
{
    QString path;
    QString joinedName;
    qsizetype nameStart = 0;
    qsizetype parentStart = 0;
    qsizetype extensionStart = 0;
    qint64 size = -1;
    // Whether the name and the whole path contain a Han character, measured
    // once when the row enters a query. The pinyin projection is only worth
    // building for values that can have one.
    bool nameHasHan = false;
    bool pathHasHan = false;
};

struct SearchMetadata
{
    QString description;
    QStringList descriptions;
    QStringList artists;
    QStringList originators;
    QStringList musicalKeys;
    QStringList tags;
    QStringList inferredTags;
    QList<MetadataField> cachedFields;
    std::optional<AcousticFeatures> acoustics;
    int sampleRate = 0;
    int bits = 0;
    int channels = 0;
    qint64 duration = -1;
    double bpm = -1;
    std::optional<bool> lossless;
};

SearchFile searchFile(const AudioFile &file);
SearchMetadata searchMetadata(const MediaProperties &properties, const QString &path = {}, const QStringList &userTags = {});
QStringList inferSearchTags(const QString &path, const MediaProperties &properties);
QString metadataSearchTerm(const MetadataField &field);

class Query
{
public:
    static std::optional<Query> parse(QStringView input, QString &error);
    static QString appendFilter(QStringView input, QStringView filter, QString &error);
    // Every qualifier the parser accepts, without the colon. The field
    // catalogue the window shows is checked against this list so a qualifier
    // cannot be documented and then rejected, or accepted and never offered.
    static QStringList fieldNames();

    bool matches(const SearchFile &file, const SearchMetadata *metadata = nullptr) const;
    bool usesMetadata() const;
    QString indexExpression() const;
    int namePriority(const SearchFile &file, const SearchMetadata *metadata) const;
    bool isEmpty() const { return terms_.isEmpty(); }

private:
    enum class Field { Any, Name, Extension, Parent, Path, Description, Artist, Originator, Tag,
                       Has, Lossless, Rate, Bits, Channels, Duration, Size, Bpm, Key };
    enum class Comparison { Equal, Less, LessEqual, Greater, GreaterEqual, Range };

    static const QHash<QString, Field> &fields();

    struct Term
    {
        Field field = Field::Any;
        Comparison comparison = Comparison::Equal;
        QString text;
        std::optional<QRegularExpression> pattern;
        double minimum = 0;
        double maximum = 0;
        bool numeric = false;
        bool negated = false;
        bool quoted = false;
        bool fuzzy = false;

        bool matches(const SearchFile &file, const SearchMetadata *metadata) const;
        bool matchesNumber(double value) const;
        bool matchesText(QStringView value, int hasHan = -1) const;
        QString indexPhrase() const;
    };

    struct Group
    {
        QList<QList<int>> alternatives{QList<int>{}};
        bool negated = false;
    };

    bool matchesGroup(int index, const SearchFile &file, const SearchMetadata *metadata) const;
    QString indexGroup(int index) const;

    QList<Term> terms_;
    QList<Group> groups_;
};

} // namespace somium
