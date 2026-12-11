#pragma once

#include "storage/preferences.h"
#include "ui/shortcutconflicts.h"

#include <QKeySequence>

#include <functional>
#include <optional>

class QWidget;

namespace somium {

// The page the dialog opens on. Menus that only expose a slice of these
// settings route here instead of owning a second, partial copy of them.
enum class PreferencesPage
{
    Typography,
    Metadata,
    Playback,
    Shortcuts,
    Workspace,
    PathAliases,
};

// `apply` runs when the reader presses Apply. It receives the settings the
// dialog would save, keeps the dialog open, and returns false when the window
// could not take them (a failed write or an unregistered global chord).
std::optional<Preferences> editPreferences(QWidget *parent, Preferences preferences, const QString &directory,
                                            const QList<ShortcutBinding> &bindings,
                                            PreferencesPage page = PreferencesPage::Typography,
                                            const std::function<bool(const Preferences &)> &apply = {});
std::optional<ClipPreset> editClipPreset(QWidget *parent, ClipPreset preset);

} // namespace somium
