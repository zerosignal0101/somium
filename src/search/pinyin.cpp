#include "search/pinyin.h"

#include <QLatin1StringView>
#include <QVarLengthArray>

#include <algorithm>
#include <cstdint>
#include <utility>

namespace somium::pinyin {
namespace {

#include "search/pinyin_table.inc"

bool han(QChar character)
{
    return character.unicode() >= 0x3400 && character.unicode() <= 0x9FFF;
}

// The readings of one character, as offsets into the flat table. Characters
// outside the generated range, and characters with no reading, yield nothing.
std::pair<std::uint16_t, std::uint16_t> readings(QChar character)
{
    const auto code = character.unicode();
    if (code < kPinyinFirst || code > kPinyinLast)
        return {0, 0};
    const auto slot = code - kPinyinFirst;
    return {kPinyinOffsets[slot], kPinyinOffsets[slot + 1]};
}

bool asciiLetterOrDigit(QChar character)
{
    const auto folded = character.toCaseFolded();
    return (folded >= u'a' && folded <= u'z') || (folded >= u'0' && folded <= u'9');
}

// Matching walks the value one character at a time. A character offers one
// token per reading, so 长 offers both "chang" and "zhang" and the walk keeps
// whichever aligns with the term. `p` is the offset into the term already
// consumed, or -1 while the term has not started yet.
bool walk(QStringView value, QStringView term, bool initials, qsizetype i, qsizetype p,
          QVarLengthArray<signed char> &memo)
{
    if (p == term.size())
        return true;
    if (i >= value.size())
        return false;
    const auto key = i * (term.size() + 2) + (p + 1);
    if (memo[key] != 0)
        return memo[key] == 1;

    const auto remember = [&memo, key](bool result) {
        memo[key] = result ? 1 : -1;
        return result;
    };

    // Feeds `length` latin characters through `at` into the term. A token that
    // overruns the term finishes the match; one that stops short hands the rest
    // to the next character.
    const auto consume = [&](qsizetype length, const auto &at) {
        if (length <= 0)
            return false;
        const auto from = p < 0 ? 0 : p;
        const auto rest = term.size() - from;
        const auto shared = qMin(length, rest);
        for (qsizetype offset = 0; offset < shared; ++offset) {
            if (term.at(from + offset) != at(offset))
                return false;
        }
        if (length >= rest)
            return true;
        return walk(value, term, initials, i + 1, from + length, memo);
    };

    const QChar character = value[i];
    const auto [first, last] = readings(character);
    if (last > first) {
        for (auto slot = first; slot < last; ++slot) {
            const QLatin1StringView syllable(kPinyinSyllables[kPinyinReadings[slot] - 1]);
            if (initials) {
                const QChar letter(syllable.front());
                if (consume(1, [letter](qsizetype) { return letter; }))
                    return remember(true);
            } else {
                const auto at = [syllable](qsizetype offset) { return QChar(syllable[offset]); };
                if (consume(syllable.size(), at))
                    return remember(true);
            }
        }
    } else if (asciiLetterOrDigit(character)) {
        const QChar folded = character.toCaseFolded();
        if (consume(1, [folded](qsizetype) { return folded; }))
            return remember(true);
    } else if (walk(value, term, initials, i + 1, p, memo)) {
        // Separators and characters without a reading contribute no latin
        // text, exactly as the projections skip them.
        return remember(true);
    }

    if (p < 0 && walk(value, term, initials, i + 1, p, memo))
        return remember(true);
    return remember(false);
}

} // namespace

QString full(QStringView value)
{
    QString result;
    result.reserve(value.size() * 3);
    for (const auto character : value) {
        const auto [first, last] = readings(character);
        if (last > first)
            result += QLatin1StringView(kPinyinSyllables[kPinyinReadings[first] - 1]);
        else if (asciiLetterOrDigit(character))
            result += character.toCaseFolded();
    }
    return result;
}

QString initials(QStringView value)
{
    QString result;
    result.reserve(value.size());
    for (const auto character : value) {
        const auto [first, last] = readings(character);
        if (last > first)
            result += QChar(kPinyinSyllables[kPinyinReadings[first] - 1][0]);
        else if (asciiLetterOrDigit(character))
            result += character.toCaseFolded();
    }
    return result;
}

bool matches(QStringView value, QStringView term, int hasHan)
{
    if (term.isEmpty())
        return false;
    if (hasHan == 0)
        return false;
    if (hasHan < 0 && std::none_of(value.cbegin(), value.cend(), han))
        return false;
    QVarLengthArray<signed char> memo(value.size() * (term.size() + 2), 0);
    if (walk(value, term, false, 0, -1, memo))
        return true;
    if (term.size() < 2)
        return false;
    std::fill(memo.begin(), memo.end(), 0);
    return walk(value, term, true, 0, -1, memo);
}

} // namespace somium::pinyin
