#include "search/searchfields.h"

#include <QCoreApplication>

namespace somium {
namespace {

QString translate(const char *text)
{
    return QCoreApplication::translate("SearchFields", text);
}

} // namespace

QList<SearchFieldInfo> searchFields()
{
    using Kind = SearchFieldInfo::Kind;
    // Order follows the reference table: text qualifiers first, then the
    // presence tests, then the numbers a reader compares against.
    return {
        {QStringLiteral("name:"), translate("Any part of the file name, split at _ - . and case changes."),
         QStringLiteral("name:whoosh"), Kind::Text},
        {QStringLiteral("ext:"), translate("The extension without the dot."), QStringLiteral("ext:wav"), Kind::Text},
        {QStringLiteral("parent:"), translate("The name of the containing folder."), QStringLiteral("parent:foley"),
         Kind::Text},
        {QStringLiteral("path:"), translate("Any part of the full path."), QStringLiteral("path:library"), Kind::Text},
        {QStringLiteral("desc:"), translate("Description or comment text, quoted for phrases."),
         QStringLiteral("desc:\"metal scrape\""), Kind::Text},
        {QStringLiteral("artist:"), translate("The artist tag."), QStringLiteral("artist:\"pro tools\""), Kind::Text},
        {QStringLiteral("orig:"), translate("The BWF originator tag."), QStringLiteral("orig:\"field recorder\""),
         Kind::Text},
        {QStringLiteral("tag:"), translate("User tags, descriptions and the keywords Somium infers from the name."),
         QStringLiteral("tag:bright"), Kind::Text},
        {QStringLiteral("has:"), translate("Present at all: desc, artist, orig, tag or key."), QStringLiteral("has:key"),
         Kind::Presence},
        {QStringLiteral("lossless:"), translate("yes or no."), QStringLiteral("lossless:no"), Kind::Presence},
        {QStringLiteral("hz:"), translate("Sample rate; khz is accepted."), QStringLiteral("hz:>=96000"),
         Kind::Number},
        {QStringLiteral("bits:"), translate("Bit depth."), QStringLiteral("bits:16"), Kind::Number},
        {QStringLiteral("ch:"), translate("Channel count."), QStringLiteral("ch:2"), Kind::Number},
        {QStringLiteral("dur:"), translate("Duration in s, ms or min; a..b for a range."), QStringLiteral("dur:1s..5s"),
         Kind::Number},
        {QStringLiteral("size:"), translate("File size in b, kb, mb, gb, or kib, mib, gib."), QStringLiteral("size:<2mb"),
         Kind::Number},
        {QStringLiteral("bpm:"), translate("Tagged tempo."), QStringLiteral("bpm:120..140"), Kind::Number},
        {QStringLiteral("key:"), translate("Tagged musical key, quoted when it has a space."), QStringLiteral("key:\"F# minor\""),
         Kind::Text},
    };
}

QList<SearchOperatorInfo> searchOperators()
{
    // The syntax stays in its own literal: a translation may reword the
    // explanation, never the characters a reader has to type.
    return {
        {QStringLiteral("word"), translate("Matches the file name and its tags; each bare word stands on its own.")},
        {QStringLiteral("\"two words\""), translate("A phrase that must appear together inside one field.")},
        {QStringLiteral("-word"), translate("Excludes the term.")},
        {QStringLiteral("a | b"), translate("Either side of the bar matches.")},
        {QStringLiteral("(a | b) c"), translate("Groups the alternatives before the rest of the query applies.")},
        {QStringLiteral("who*sh  w?osh"), translate("Wildcards inside a term.")},
        {QStringLiteral("/whoosh_\\d{4}/"), translate("A bounded regular expression.")},
        {QStringLiteral("~whoos"), translate("One edit away; matches rank lower.")},
        {QStringLiteral("hz:>=96000  dur:1s..3s"), translate("Comparisons and inclusive ranges on number fields.")},
    };
}

} // namespace somium
