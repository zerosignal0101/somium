#include "ui/shortcutconflicts.h"

#include <QCoreApplication>

namespace somium {
namespace {

struct ShortcutsText {
    Q_DECLARE_TR_FUNCTIONS(Shortcuts)
};

} // namespace

bool isReservedShortcut(const QKeySequence &key)
{
    return key == QKeySequence(Qt::Key_Tab) || key == QKeySequence(Qt::Key_Backtab)
        || key == QKeySequence(Qt::Key_Up) || key == QKeySequence(Qt::Key_Down)
        || QKeySequence::keyBindings(QKeySequence::SelectAll).contains(key);
}

QList<QKeySequence> shortcutKeys(const ShortcutBinding &binding, const QHash<QString, QString> &overrides)
{
    const auto entry = overrides.constFind(binding.id);
    if (entry == overrides.cend())
        return binding.defaults;
    if (entry->isEmpty())
        return {};
    const auto key = QKeySequence::fromString(*entry, QKeySequence::PortableText);
    if (key.count() != 1 || key[0].key() == Qt::Key_unknown || isReservedShortcut(key))
        return binding.defaults;
    return {key};
}

QList<ShortcutProblem> shortcutProblems(const QList<ShortcutBinding> &bindings,
                                        const QHash<QString, QString> &overrides,
                                        const QKeySequence &globalRecall, bool globalRecallEnabled)
{
    QList<ShortcutProblem> problems;
    QHash<QKeySequence, qsizetype> claimed;
    for (qsizetype index = 0; index < bindings.size(); ++index) {
        const auto &binding = bindings.at(index);
        const auto customText = overrides.value(binding.id);
        const auto custom = QKeySequence::fromString(customText, QKeySequence::PortableText);
        if (!customText.isEmpty() && isReservedShortcut(custom)) {
            problems.append({ShortcutProblemKind::ReservedKey, custom, {binding.id},
                             ShortcutsText::tr("%1 uses a key reserved for navigation or selection.").arg(binding.label)});
            continue;
        }
        for (const auto &key : shortcutKeys(binding, overrides)) {
            const auto other = claimed.constFind(key);
            if (other == claimed.cend()) {
                claimed.insert(key, index);
                continue;
            }
            const auto &owner = bindings.at(*other);
            problems.append({ShortcutProblemKind::DuplicateKey, key, {owner.id, binding.id},
                             ShortcutsText::tr("%1 is assigned to both %2 and %3.")
                                 .arg(key.toString(QKeySequence::NativeText), owner.label, binding.label)});
        }
    }
    // A recall chord that a command already answers to would register but then
    // only fire while the window is elsewhere; name the command it collides
    // with once the table itself is clean, so the list stays actionable.
    if (problems.isEmpty() && globalRecallEnabled && !globalRecall.isEmpty()) {
        if (const auto other = claimed.constFind(globalRecall); other != claimed.cend()) {
            problems.append({ShortcutProblemKind::RecallDuplicate, globalRecall, {bindings.at(*other).id},
                             ShortcutsText::tr("%1 is assigned to both global recall and %2.")
                                 .arg(globalRecall.toString(QKeySequence::NativeText), bindings.at(*other).label)});
        }
    }
    return problems;
}

} // namespace somium
