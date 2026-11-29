#pragma once

#include "storage/preferences.h"

#include <QKeySequence>

#include <optional>

class QWidget;

namespace somium {

struct ShortcutBinding
{
    QString id;
    QString label;
    QList<QKeySequence> defaults;
};

QList<QKeySequence> shortcutKeys(const ShortcutBinding &binding, const QHash<QString, QString> &overrides);
std::optional<Preferences> editPreferences(QWidget *parent, Preferences preferences, const QString &directory,
                                            const QList<ShortcutBinding> &bindings);
std::optional<ClipPreset> editClipPreset(QWidget *parent, ClipPreset preset);

} // namespace somium
