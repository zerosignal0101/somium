#include "search/searchfields.h"

#include <QCoreApplication>

namespace somium {
namespace {

// lupdate only follows a declared tr context, so the table entries go through
// a class instead of a file-local helper that passed the context by hand.
struct SearchFieldsText {
    Q_DECLARE_TR_FUNCTIONS(SearchFields)
};

} // namespace

QList<SearchFieldInfo> searchFields()
{
    using Kind = SearchFieldInfo::Kind;
    // Order follows the reference table: text qualifiers first, then the
    // presence tests, then the numbers a reader compares against.
    return {
        {QStringLiteral("name:"), SearchFieldsText::tr("Any part of the file name, split at _ - . and case changes."),
         QStringLiteral("name:whoosh"), Kind::Text},
        {QStringLiteral("ext:"), SearchFieldsText::tr("The extension without the dot."), QStringLiteral("ext:wav"), Kind::Text},
        {QStringLiteral("parent:"), SearchFieldsText::tr("The name of the containing folder."), QStringLiteral("parent:foley"),
         Kind::Text},
        {QStringLiteral("path:"), SearchFieldsText::tr("Any part of the full path."), QStringLiteral("path:library"), Kind::Text},
        {QStringLiteral("desc:"), SearchFieldsText::tr("Description or comment text, quoted for phrases."),
         QStringLiteral("desc:\"metal scrape\""), Kind::Text},
        {QStringLiteral("artist:"), SearchFieldsText::tr("The artist tag."), QStringLiteral("artist:\"pro tools\""), Kind::Text},
        {QStringLiteral("orig:"), SearchFieldsText::tr("The BWF originator tag."), QStringLiteral("orig:\"field recorder\""),
         Kind::Text},
        {QStringLiteral("tag:"), SearchFieldsText::tr("User tags, descriptions and the keywords Somium infers from the name."),
         QStringLiteral("tag:bright"), Kind::Text},
        {QStringLiteral("has:"), SearchFieldsText::tr("Present at all: desc, artist, orig, tag or key."), QStringLiteral("has:key"),
         Kind::Presence},
        {QStringLiteral("lossless:"), SearchFieldsText::tr("yes or no."), QStringLiteral("lossless:no"), Kind::Presence},
        {QStringLiteral("hz:"), SearchFieldsText::tr("Sample rate; khz is accepted."), QStringLiteral("hz:>=96000"),
         Kind::Number},
        {QStringLiteral("bits:"), SearchFieldsText::tr("Bit depth."), QStringLiteral("bits:16"), Kind::Number},
        {QStringLiteral("ch:"), SearchFieldsText::tr("Channel count."), QStringLiteral("ch:2"), Kind::Number},
        {QStringLiteral("dur:"), SearchFieldsText::tr("Duration in s, ms or min; a..b for a range."), QStringLiteral("dur:1s..5s"),
         Kind::Number},
        {QStringLiteral("size:"), SearchFieldsText::tr("File size in b, kb, mb, gb, or kib, mib, gib."), QStringLiteral("size:<2mb"),
         Kind::Number},
        {QStringLiteral("bpm:"), SearchFieldsText::tr("Tagged tempo."), QStringLiteral("bpm:120..140"), Kind::Number},
        {QStringLiteral("key:"), SearchFieldsText::tr("Tagged musical key, quoted when it has a space."), QStringLiteral("key:\"F# minor\""),
         Kind::Text},
    };
}

QList<SearchOperatorInfo> searchOperators()
{
    // The syntax stays in its own literal: a translation may reword the
    // explanation, never the characters a reader has to type.
    return {
        {QStringLiteral("word"), SearchFieldsText::tr("Matches the file name and its tags; each bare word stands on its own.")},
        {QStringLiteral("\"two words\""), SearchFieldsText::tr("A phrase that must appear together inside one field.")},
        {QStringLiteral("-word"), SearchFieldsText::tr("Excludes the term.")},
        {QStringLiteral("a | b"), SearchFieldsText::tr("Either side of the bar matches.")},
        {QStringLiteral("(a | b) c"), SearchFieldsText::tr("Groups the alternatives before the rest of the query applies.")},
        {QStringLiteral("who*sh  w?osh"), SearchFieldsText::tr("Wildcards inside a term.")},
        {QStringLiteral("/whoosh_\\d{4}/"), SearchFieldsText::tr("A bounded regular expression.")},
        {QStringLiteral("~whoos"), SearchFieldsText::tr("One edit away; matches rank lower.")},
        {QStringLiteral("hz:>=96000  dur:1s..3s"), SearchFieldsText::tr("Comparisons and inclusive ranges on number fields.")},
    };
}

} // namespace somium
