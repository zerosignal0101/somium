#pragma once

#include <QList>
#include <QString>

namespace somium {

// The qualifier vocabulary the query parser accepts, with the sentence and the
// worked sample that the search field's completion, its hint strip and the
// Search page of the reference all quote. Keeping one copy is the point: a
// reader who learns `hz:>=96000` from the hint strip must find the same field
// in the completion popup and in Help.
struct SearchFieldInfo
{
    enum class Kind { Text, Presence, Number };

    QString prefix;   // "dur:" - syntax, never translated
    QString summary;  // what the field matches
    QString example;  // syntax sample, never translated
    Kind kind = Kind::Text;
};

// Operators that are not qualifiers. They are shown together with the fields
// because a reader looking up one usually needs the other.
struct SearchOperatorInfo
{
    QString syntax;
    QString summary;
};

QList<SearchFieldInfo> searchFields();
QList<SearchOperatorInfo> searchOperators();

} // namespace somium
