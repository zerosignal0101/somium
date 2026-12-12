#include "search/query.h"

#include "search/pinyin.h"

#include <QCoreApplication>
#include <QHash>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace somium {
namespace {

QString fold(QStringView text)
{
    return text.toString().normalized(QString::NormalizationForm_KC).toCaseFolded();
}

bool separator(QChar character)
{
    return character.isSpace() || character == u'_' || character == u'-' || character == u'.';
}

QString diagnostic(const char *text)
{
    return QCoreApplication::translate("Query", text);
}

bool closeWord(QStringView left, QStringView right)
{
    if (std::abs(left.size() - right.size()) > 1)
        return false;
    if (left.size() > right.size())
        std::swap(left, right);
    qsizetype difference = 0;
    while (difference < left.size() && left[difference] == right[difference])
        ++difference;
    if (difference == left.size())
        return true;
    return left.sliced(difference + (left.size() == right.size() ? 1 : 0)) == right.sliced(difference + 1);
}

// A term that could be a pinyin spelling: the parser stores folded text, so
// the alphabet is the lowercase one plus digits. Mixed-script terms are left
// to the substring test.
bool latinTerm(const QString &text)
{
    return !text.isEmpty() && std::all_of(text.cbegin(), text.cend(), [](QChar character) {
        return (character >= u'a' && character <= u'z') || (character >= u'0' && character <= u'9');
    });
}

} // namespace

// Keywords a file earns by itself: the words in its name, the description and
// its duration band. The containing folders are deliberately not mined here;
// they belong to path: and parent:, so a bare term never answers for a folder.
QStringList inferSearchTags(const QString &path, const MediaProperties &properties)
{
    if (path.isEmpty())
        return {};
    static const QRegularExpression boundaries(QStringLiteral(
        "(?<=[\\p{Ll}])(?=[\\p{Lu}])|(?<=[\\p{Lu}])(?=[\\p{Lu}][\\p{Ll}])|"
        "(?<=[\\p{L}])(?=[\\p{N}])|(?<=[\\p{N}])(?=[\\p{L}])"));
    static const QRegularExpression words(QStringLiteral("[\\p{L}][\\p{L}\\p{M}]*"));
    static const QSet<QString> common{
        QStringLiteral("the"), QStringLiteral("and"), QStringLiteral("for"), QStringLiteral("with"),
        QStringLiteral("this"), QStringLiteral("from"), QStringLiteral("file"), QStringLiteral("audio"),
        QStringLiteral("take"), QStringLiteral("sound"), QStringLiteral("sounds"),
    };
    QStringList result;
    QSet<QString> seen;
    const auto add = [&](const QString &word) {
        if (result.size() < 48 && !seen.contains(word)) {
            seen.insert(word);
            result.append(word);
        }
    };
    const auto addWords = [&](const QString &text) {
        if (result.size() >= 48 || text.isEmpty())
            return;
        auto split = text.left(4096).normalized(QString::NormalizationForm_KC);
        split.replace(boundaries, QStringLiteral(" "));
        for (const auto &match : words.globalMatch(split)) {
            const auto word = fold(match.capturedView());
            if ((word.size() >= 3 || (word.size() >= 2 && word.front().unicode() >= 0x3000))
                && word.size() <= 48 && !common.contains(word))
                add(word);
            if (result.size() >= 48)
                break;
        }
    };
    if (properties.durationMs >= 0) {
        if (properties.durationMs < 1000)
            add(QStringLiteral("subsecond"));
        else if (properties.durationMs <= 5000)
            add(QStringLiteral("short"));
        else if (properties.durationMs > 30000)
            add(QStringLiteral("long"));
    }
    const auto name = path.section(u'/', -1);
    const auto dot = name.lastIndexOf(u'.');
    addWords(dot > 0 ? name.first(dot) : name);
    for (const auto &tag : properties.tags) {
        if (tag.key == u"description")
            addWords(tag.value.toString());
    }
    return result;
}

SearchFile searchFile(const AudioFile &file)
{
    SearchFile result;
    result.path = fold(file.path);
    result.size = file.size;
    const auto slash = result.path.lastIndexOf(u'/');
    result.nameStart = slash + 1;
    result.parentStart = slash > 0 ? result.path.lastIndexOf(u'/', slash - 1) + 1 : 0;
    const auto dot = result.path.lastIndexOf(u'.');
    result.extensionStart = dot > result.nameStart ? dot + 1 : result.path.size();
    const auto name = QStringView(result.path).sliced(result.nameStart);
    const auto isHan = [](QChar character) {
        return character.unicode() >= 0x3400 && character.unicode() <= 0x9FFF;
    };
    result.nameHasHan = std::any_of(name.begin(), name.end(), isHan);
    result.pathHasHan = result.nameHasHan || std::any_of(result.path.cbegin(), result.path.cend(), isHan);
    if (std::any_of(name.begin(), name.end(), separator)) {
        result.joinedName.reserve(name.size());
        for (const auto character : name) {
            if (!separator(character))
                result.joinedName.append(character);
        }
    }
    return result;
}

SearchMetadata searchMetadata(const MediaProperties &properties, const QString &path, const QStringList &userTags)
{
    SearchMetadata result;
    result.sampleRate = properties.sampleRate;
    result.bits = properties.bits;
    result.channels = properties.channels;
    result.duration = properties.durationMs;
    result.lossless = properties.lossless;
    result.inferredTags = inferSearchTags(path, properties);
    for (const auto &tag : userTags)
        result.tags.append(fold(tag));
    for (const auto &tag : properties.tags) {
        const auto text = fold(tag.value.toString());
        if (tag.key == QStringLiteral("description") || tag.key == QStringLiteral("comment")) {
            result.descriptions.append(text);
            if (result.description.isEmpty() || tag.key == QStringLiteral("description"))
                result.description = tag.value.toString();
        } else if (tag.key == QStringLiteral("artist") || tag.key == QStringLiteral("album_artist"))
            result.artists.append(text);
        else if (tag.key == QStringLiteral("originator"))
            result.originators.append(text);
        else if (tag.key == u"initial_key" || tag.key == u"initialkey" || tag.key == u"key"
                 || tag.key == u"tkey" || tag.key == u"musical_key" || tag.key == u"root_note") {
            if (!text.trimmed().isEmpty())
                result.musicalKeys.append(text.simplified());
        } else if (tag.key == QStringLiteral("bpm") || tag.key == QStringLiteral("tbpm")) {
            bool valid = false;
            const auto bpm = text.toDouble(&valid);
            if (valid && std::isfinite(bpm) && bpm > 0)
                result.bpm = bpm;
        }
        result.tags.append(text);
    }
    return result;
}

QString metadataSearchTerm(const MetadataField &field)
{
    if (!field.value.isValid())
        return {};
    const auto &key = field.key;
    if (key == u"lossless")
        return field.value.toBool() ? QStringLiteral("lossless:yes") : QStringLiteral("lossless:no");
    if (key == u"duration")
        return QStringLiteral("dur:%1ms").arg(field.value.toLongLong());
    if (key == u"bpm" || key == u"tbpm")
        return QStringLiteral("bpm:") + field.value.toString().trimmed();
    if (key == u"hz" || key == u"bits" || key == u"ch" || key == u"size")
        return key + u':' + field.value.toString();
    if (key == u"codec" || key == u"bitrate" || key == u"layout" || key == u"modified" || key == u"status"
        || key == u"user_tags" || key == u"inferred_keywords")
        return {};

    QStringView qualifier = u"tag";
    if (key == u"file_name") qualifier = u"name";
    else if (key == u"extension") qualifier = u"ext";
    else if (key == u"parent") qualifier = u"parent";
    else if (key == u"full_path") qualifier = u"path";
    else if (key == u"description" || key == u"comment") qualifier = u"desc";
    else if (key == u"artist" || key == u"album_artist") qualifier = u"artist";
    else if (key == u"originator") qualifier = u"orig";
    else if (key == u"key" || key == u"root_note" || key == u"musical_key" || key == u"initial_key"
             || key == u"initialkey" || key == u"tkey") qualifier = u"key";

    auto value = field.value.toString().trimmed();
    if (value.isEmpty())
        return {};
    value.replace(u'\\', QStringLiteral("\\\\"));
    value.replace(u'"', QStringLiteral("\\\""));
    return qualifier.toString() + QStringLiteral(":\"") + value + u'"';
}

QString Query::appendFilter(QStringView input, QStringView filter, QString &error)
{
    const auto query = parse(input, error);
    if (!query || filter.isEmpty())
        return {};
    auto text = input.trimmed().toString();
    if (!query->groups_.isEmpty() && query->groups_.constFirst().alternatives.size() > 1)
        text = u'(' + text + u')';
    if (!text.isEmpty())
        text += u' ';
    text += filter;
    return parse(text, error) ? text : QString{};
}

const QHash<QString, Query::Field> &Query::fields()
{
    static const QHash<QString, Field> table = {
        {QStringLiteral("name"), Field::Name}, {QStringLiteral("ext"), Field::Extension},
        {QStringLiteral("parent"), Field::Parent}, {QStringLiteral("path"), Field::Path},
        {QStringLiteral("desc"), Field::Description}, {QStringLiteral("artist"), Field::Artist},
        {QStringLiteral("orig"), Field::Originator}, {QStringLiteral("tag"), Field::Tag},
        {QStringLiteral("has"), Field::Has}, {QStringLiteral("lossless"), Field::Lossless},
        {QStringLiteral("hz"), Field::Rate}, {QStringLiteral("bits"), Field::Bits}, {QStringLiteral("ch"), Field::Channels},
        {QStringLiteral("dur"), Field::Duration}, {QStringLiteral("size"), Field::Size}, {QStringLiteral("bpm"), Field::Bpm},
        {QStringLiteral("key"), Field::Key},
    };
    return table;
}

QStringList Query::fieldNames()
{
    auto names = fields().keys();
    names.sort();
    return names;
}

std::optional<Query> Query::parse(QStringView input, QString &error)
{
    const auto &fields = Query::fields();
    static const QRegularExpression number(QStringLiteral(R"(^(\d+(?:\.\d+)?|\.\d+)([a-z]*)$)"));
    const auto numericValue = [](QStringView token, Field field) -> std::optional<double> {
        const auto match = number.matchView(token);
        if (!match.hasMatch())
            return std::nullopt;
        const auto unit = match.capturedView(2);
        double factor = 1;
        if (field == Field::Duration) {
            if (unit.isEmpty() || unit == u"s")
                factor = 1000;
            else if (unit == u"min")
                factor = 60000;
            else if (unit != u"ms")
                return std::nullopt;
        } else if (field == Field::Size) {
            if (unit == u"kb") factor = 1'000;
            else if (unit == u"mb") factor = 1'000'000;
            else if (unit == u"gb") factor = 1'000'000'000;
            else if (unit == u"kib") factor = 1'024;
            else if (unit == u"mib") factor = 1'048'576;
            else if (unit == u"gib") factor = 1'073'741'824;
            else if (!unit.isEmpty() && unit != u"b") return std::nullopt;
        } else if (field == Field::Rate && unit == u"khz") {
            factor = 1000;
        } else if (!unit.isEmpty() && (field != Field::Rate || unit != u"hz")) {
            return std::nullopt;
        }
        bool ok = false;
        const auto value = match.capturedView(1).toDouble(&ok) * factor;
        return ok && std::isfinite(value) ? std::optional<double>{value} : std::nullopt;
    };

    error.clear();
    Query query;
    QList<int> active{0};
    query.groups_.append(Group{});
    const auto invalidGroup = [&error] {
        error = diagnostic("Enter a search term on either side of | and close any open group.");
        return std::optional<Query>{};
    };
    qsizetype offset = 0;
    while (offset < input.size()) {
        if (input[offset].isSpace()) {
            ++offset;
            continue;
        }
        auto &group = query.groups_[active.last()];
        if (input[offset] == u')') {
            if (active.size() == 1 || group.alternatives.last().isEmpty())
                return invalidGroup();
            active.removeLast();
            ++offset;
            continue;
        }
        if (input[offset] == u'|') {
            if (group.alternatives.last().isEmpty())
                return invalidGroup();
            group.alternatives.append(QList<int>{});
            ++offset;
            continue;
        }
        Term term;
        if (input[offset] == u'-') {
            term.negated = true;
            ++offset;
        }
        if (offset < input.size() && input[offset] == u'(') {
            if (active.size() >= 16)
                return invalidGroup();
            const auto child = static_cast<int>(query.groups_.size());
            group.alternatives.last().append(-child - 1);
            Group nested;
            nested.negated = term.negated;
            query.groups_.append(std::move(nested));
            active.append(child);
            ++offset;
            continue;
        }
        auto prefixEnd = offset;
        while (prefixEnd < input.size() && input[prefixEnd].isLetter())
            ++prefixEnd;
        if (prefixEnd > offset && prefixEnd < input.size() && input[prefixEnd] == u':') {
            const auto name = fold(input.sliced(offset, prefixEnd - offset));
            const auto field = fields.constFind(name);
            if (field == fields.cend()) {
                error = diagnostic("Unknown search field %1.").arg(name);
                return std::nullopt;
            }
            term.field = field.value();
            offset = prefixEnd + 1;
        }
        QString token;
        bool regex = false;
        if (offset < input.size() && input[offset] == u'/') {
            for (auto end = offset + 1; end < input.size(); ++end) {
                if (input[end] == u'\\' && end + 1 < input.size()) {
                    ++end;
                } else if (input[end] == u'/' && (end + 1 == input.size() || input[end + 1].isSpace()
                                                || input[end + 1] == u')' || input[end + 1] == u'|')) {
                    token = input.sliced(offset + 1, end - offset - 1).toString();
                    offset = end + 1;
                    regex = true;
                    break;
                }
            }
        }
        if (!regex && offset < input.size() && input[offset] == u'"') {
            term.quoted = true;
            ++offset;
            while (offset < input.size() && input[offset] != u'"') {
                if (input[offset] == u'\\' && offset + 1 < input.size()
                    && (input[offset + 1] == u'\\' || input[offset + 1] == u'"'))
                    ++offset;
                token.append(input[offset++]);
            }
            if (offset == input.size() || (++offset < input.size() && !input[offset].isSpace()
                                          && input[offset] != u')' && input[offset] != u'|')) {
                error = diagnostic("Close the quoted phrase and separate it from the next term.");
                return std::nullopt;
            }
        } else if (!regex) {
            const auto start = offset;
            while (offset < input.size() && !input[offset].isSpace() && input[offset] != u'"'
                   && input[offset] != u'|' && input[offset] != u'(' && input[offset] != u')')
                ++offset;
            if (offset < input.size() && input[offset] == u'"') {
                error = diagnostic("Start a quoted phrase after a space or a field name.");
                return std::nullopt;
            }
            token = input.sliced(start, offset - start).toString();
        }
        if (token.isEmpty()) {
            error = diagnostic("Enter a search value.");
            return std::nullopt;
        }
        term.text = fold(token);
        term.numeric = term.field >= Field::Rate && term.field <= Field::Bpm;
        if (term.numeric) {
            auto value = QStringView(term.text);
            const auto range = value.indexOf(u"..");
            if (range >= 0) {
                term.comparison = Comparison::Range;
            } else if (value.startsWith(u">=") || value.startsWith(u"<=")) {
                term.comparison = value.front() == u'>' ? Comparison::GreaterEqual : Comparison::LessEqual;
                value = value.sliced(2);
            } else if (value.startsWith(u'>') || value.startsWith(u'<')) {
                term.comparison = value.front() == u'>' ? Comparison::Greater : Comparison::Less;
                value = value.sliced(1);
            }
            const auto minimum = numericValue(range >= 0 ? value.first(range) : value, term.field);
            const auto maximum = range >= 0 ? numericValue(value.sliced(range + 2), term.field) : minimum;
            if (!minimum || !maximum || *maximum < *minimum) {
                error = diagnostic("Invalid numeric search value %1.").arg(token);
                return std::nullopt;
            }
            term.minimum = *minimum;
            term.maximum = *maximum;
        } else if (term.field == Field::Has) {
            if (term.text != u"desc" && term.text != u"description" && term.text != u"artist"
                && term.text != u"orig" && term.text != u"tag" && term.text != u"key") {
                error = diagnostic("Unknown metadata presence check %1.").arg(token);
                return std::nullopt;
            }
        } else if (term.field == Field::Lossless) {
            if (term.text != u"yes" && term.text != u"no") {
                error = diagnostic("Use lossless:yes or lossless:no.");
                return std::nullopt;
            }
        } else if (regex || (!term.quoted && (token.contains(u'*') || token.contains(u'?')))) {
            if (token.size() > 256) {
                error = diagnostic("Keep patterns to 256 characters or fewer.");
                return std::nullopt;
            }
            const auto expression = regex ? token
                : QRegularExpression::wildcardToRegularExpression(term.text,
                    QRegularExpression::UnanchoredWildcardConversion | QRegularExpression::NonPathWildcardConversion);
            term.pattern.emplace(QStringLiteral("(*LIMIT_MATCH=30000)(*LIMIT_DEPTH=100)") + expression,
                QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
            if (!term.pattern->isValid()) {
                error = diagnostic("Invalid search pattern. %1").arg(term.pattern->errorString());
                return std::nullopt;
            }
        } else if (!term.quoted && term.text.startsWith(u'~')) {
            term.text.remove(0, 1);
            term.fuzzy = true;
            if (term.text.size() < 3 || term.text.size() > 64) {
                error = diagnostic("Enter a fuzzy search term with 3 to 64 characters.");
                return std::nullopt;
            }
        }
        if (query.terms_.size() >= 128) {
            error = diagnostic("Use at most 128 search terms.");
            return std::nullopt;
        }
        group.alternatives.last().append(static_cast<int>(query.terms_.size()) + 1);
        query.terms_.append(std::move(term));
    }
    if (active.size() != 1 || (query.groups_.first().alternatives.size() > 1
        && query.groups_.first().alternatives.last().isEmpty()))
        return invalidGroup();
    if (query.groups_.size() == 1 && query.groups_.first().alternatives.size() == 1)
        query.groups_.clear();
    return query;
}

bool Query::Term::matchesNumber(double value) const
{
    if (value < 0)
        return false;
    switch (comparison) {
    case Comparison::Equal: return value == minimum;
    case Comparison::Less: return value < minimum;
    case Comparison::LessEqual: return value <= minimum;
    case Comparison::Greater: return value > minimum;
    case Comparison::GreaterEqual: return value >= minimum;
    case Comparison::Range: return value >= minimum && value <= maximum;
    }
    return false;
}

bool Query::Term::matchesText(QStringView value, int hasHan) const
{
    if (pattern)
        return pattern->matchView(value.first(qMin<qsizetype>(value.size(), 16384))).hasMatch();
    if (value.contains(text))
        return true;
    // A bare latin word also answers to the Mandarin reading of the value:
    // full spelling, then initials from two characters up. Phrases, patterns
    // and fuzzy terms stay literal.
    if (!quoted && latinTerm(text) && pinyin::matches(value, text, hasHan))
        return true;
    if (!fuzzy)
        return false;
    qsizetype start = 0;
    for (qsizetype position = 0; position <= value.size(); ++position) {
        if (position == value.size() || !value[position].isLetterOrNumber()) {
            if (position > start && closeWord(value.sliced(start, position - start), text))
                return true;
            start = position + 1;
        }
    }
    return false;
}

bool Query::Term::matches(const SearchFile &file, const SearchMetadata *metadata) const
{
    const auto path = QStringView(file.path);
    const auto name = path.sliced(file.nameStart);
    const auto parent = path.mid(file.parentStart, qMax<qsizetype>(0, file.nameStart - file.parentStart - 1));
    const auto nameMatches = [&] {
        return matchesText(name, file.nameHasHan ? 1 : 0)
            || (!quoted && !pattern && QStringView(file.joinedName).contains(text));
    };
    const auto tagMatches = [this](const QStringList &fields) {
        return std::any_of(fields.cbegin(), fields.cend(), [this](const QString &field) { return matchesText(field); });
    };
    switch (field) {
    // A bare term reads the file's own name and its tags. Folder names are not
    // a source: with subfolders listed, a term that matched an ancestor would
    // return files whose names never matched, and the row gives no hint why it
    // is there. path: and parent: ask for the path when that is what is meant.
    case Field::Any: return nameMatches() || (metadata && (tagMatches(metadata->tags)
                                                           || tagMatches(metadata->inferredTags)));
    case Field::Name: return nameMatches();
    case Field::Extension: return pattern || fuzzy ? matchesText(path.sliced(file.extensionStart))
                                                    : path.sliced(file.extensionStart) == text;
    case Field::Parent: return matchesText(parent, file.pathHasHan ? 1 : 0);
    case Field::Path: return matchesText(path, file.pathHasHan ? 1 : 0);
    case Field::Description: return metadata && tagMatches(metadata->descriptions);
    case Field::Artist: return metadata && tagMatches(metadata->artists);
    case Field::Originator: return metadata && tagMatches(metadata->originators);
    case Field::Tag: return metadata && (tagMatches(metadata->tags) || tagMatches(metadata->inferredTags));
    case Field::Has:
        if (!metadata)
            return false;
        if (text == u"desc" || text == u"description")
            return !metadata->descriptions.isEmpty();
        if (text == u"artist")
            return !metadata->artists.isEmpty();
        if (text == u"orig")
            return !metadata->originators.isEmpty();
        if (text == u"key")
            return !metadata->musicalKeys.isEmpty();
        return !metadata->tags.isEmpty();
    case Field::Lossless: return metadata && metadata->lossless && *metadata->lossless == (text == u"yes");
    case Field::Rate: return metadata && metadata->sampleRate > 0 && matchesNumber(metadata->sampleRate);
    case Field::Bits: return metadata && metadata->bits > 0 && matchesNumber(metadata->bits);
    case Field::Channels: return metadata && metadata->channels > 0 && matchesNumber(metadata->channels);
    case Field::Duration: return metadata && matchesNumber(metadata->duration);
    case Field::Size: return matchesNumber(static_cast<double>(file.size));
    case Field::Bpm: return metadata && matchesNumber(metadata->bpm);
    case Field::Key:
        return metadata && (pattern || fuzzy ? tagMatches(metadata->musicalKeys)
                                              : metadata->musicalKeys.contains(text.simplified()));
    }
    return false;
}

bool Query::matches(const SearchFile &file, const SearchMetadata *metadata) const
{
    if (!groups_.isEmpty())
        return matchesGroup(0, file, metadata);
    return std::all_of(terms_.cbegin(), terms_.cend(), [&](const Term &term) {
        return term.matches(file, metadata) != term.negated;
    });
}

bool Query::matchesGroup(int index, const SearchFile &file, const SearchMetadata *metadata) const
{
    const auto &group = groups_.at(index);
    const auto matchesAlternative = [&](const QList<int> &alternative) {
        return std::all_of(alternative.cbegin(), alternative.cend(), [&](int part) {
            if (part < 0)
                return matchesGroup(-part - 1, file, metadata);
            const auto &term = terms_.at(part - 1);
            return term.matches(file, metadata) != term.negated;
        });
    };
    return std::any_of(group.alternatives.cbegin(), group.alternatives.cend(), matchesAlternative) != group.negated;
}

bool Query::usesMetadata() const
{
    return std::any_of(terms_.cbegin(), terms_.cend(), [](const Term &term) {
        return term.field == Field::Any || (term.field >= Field::Description && term.field <= Field::Duration)
            || term.field == Field::Bpm || term.field == Field::Key;
    });
}

QString Query::Term::indexPhrase() const
{
    if (negated || numeric || fuzzy || pattern || field == Field::Has || field == Field::Lossless || field == Field::Key
        || text.contains(QChar(u'\0'))
        || text.toUcs4().size() < 3)
        return {};
    auto quoted = text;
    quoted.replace(u'"', QStringLiteral("\"\""));
    return u'"' + quoted + u'"';
}

QString Query::indexGroup(int index) const
{
    const auto &group = groups_.at(index);
    if (group.negated)
        return {};
    QStringList alternatives;
    for (const auto &alternative : group.alternatives) {
        QStringList terms;
        for (int part : alternative) {
            const auto phrase = part < 0 ? indexGroup(-part - 1) : terms_.at(part - 1).indexPhrase();
            if (!phrase.isEmpty())
                terms.append(phrase);
        }
        if (terms.isEmpty())
            return {};
        alternatives.append(terms.join(QStringLiteral(" AND ")));
    }
    return alternatives.size() == 1 ? alternatives.first()
        : u'(' + alternatives.join(QStringLiteral(" OR ")) + u')';
}

QString Query::indexExpression() const
{
    if (!groups_.isEmpty())
        return indexGroup(0);
    QStringList phrases;
    for (const auto &term : terms_) {
        const auto phrase = term.indexPhrase();
        if (!phrase.isEmpty())
            phrases.append(phrase);
    }
    return phrases.join(QStringLiteral(" AND "));
}

int Query::namePriority(const SearchFile &file, const SearchMetadata *metadata) const
{
    int priority = 0;
    for (const auto &term : terms_) {
        if (term.field != Field::Any || term.negated || term.pattern)
            continue;
        if (QStringView(file.path).sliced(file.nameStart).contains(term.text)
            || (!term.quoted && QStringView(file.joinedName).contains(term.text))
            || (!term.quoted && latinTerm(term.text)
                && pinyin::matches(QStringView(file.path).sliced(file.nameStart), term.text,
                                   file.nameHasHan ? 1 : 0)))
            priority += 4;
        else if (metadata && (metadata->tags.contains(term.text) || metadata->inferredTags.contains(term.text)
                 || std::any_of(metadata->tags.cbegin(), metadata->tags.cend(), [&](const QString &tag) {
                     return QStringView(tag).contains(term.text);
                 })))
            priority += 2;
        else if (term.fuzzy && term.matches(file, metadata))
            ++priority;
    }
    return priority;
}

} // namespace somium
