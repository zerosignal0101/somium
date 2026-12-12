#pragma once

#include <QString>
#include <QStringView>

namespace somium::pinyin {

// Whether `term` matches `value` through its Mandarin reading. `term` is a
// folded latin word: it matches the concatenated syllables ("beijing" in
// "北京"), and, from two characters up, the initials ("bj"). Values without a
// Han character never match; the ordinary substring test has already failed
// for them before this is consulted.
// `hasHan` is -1 when the caller does not know, 0 when the value is known to be
// pure latin, and 1 when it is known to contain a Han character.
bool matches(QStringView value, QStringView term, int hasHan = -1);

// Exposed for diagnostics and tests: the two latin projections of a value.
QString full(QStringView value);
QString initials(QStringView value);

} // namespace somium::pinyin
