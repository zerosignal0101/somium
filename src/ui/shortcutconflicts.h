#pragma once

#include <QHash>
#include <QKeySequence>
#include <QList>
#include <QString>

namespace somium {

// One customizable command. The id keys the override table in the profile, the
// label is what the shortcut table and the conflict messages name.
struct ShortcutBinding
{
    QString id;
    QString label;
    QList<QKeySequence> defaults;
};

// Why a set of overrides cannot be saved. The dialog resolves the effective
// keys once, then both marks the affected rows and explains the block from any
// page, so a conflict is never only visible next to the field that caused it.
enum class ShortcutProblemKind
{
    ReservedKey,
    DuplicateKey,
    RecallDuplicate,
};

struct ShortcutProblem
{
    ShortcutProblemKind kind = ShortcutProblemKind::DuplicateKey;
    QKeySequence key;
    QList<QString> bindingIds;
    QString message;
};

// Tab, the arrows, and the selection keys belong to navigation and text entry.
bool isReservedShortcut(const QKeySequence &key);

// The keys a command actually answers to: the override when it is a single
// usable chord, the defaults otherwise, and nothing when the override is empty.
QList<QKeySequence> shortcutKeys(const ShortcutBinding &binding, const QHash<QString, QString> &overrides);

// Every conflict in the table. Global-recall key validity is the platform's
// call and stays with the caller; this reports a recall chord that another
// command already claims.
QList<ShortcutProblem> shortcutProblems(const QList<ShortcutBinding> &bindings,
                                        const QHash<QString, QString> &overrides,
                                        const QKeySequence &globalRecall, bool globalRecallEnabled);

} // namespace somium
