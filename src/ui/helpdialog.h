#pragma once

#include "ui/theme.h"

#include <QDialog>
#include <QList>
#include <QString>

class QTabWidget;
class QVBoxLayout;
class QWidget;

namespace somium {

class MarkSwatch;

// The window leans on gestures and modifiers nothing on screen names: nothing
// says that Shift turns a drag into a selection, that right-click keeps a
// second, native menu behind Shift, or that the little mark before every file
// name encodes two facts at once. Each of those is reachable from the surface
// where the question comes up - Selection for the canvas, the table header for
// the marks - and all of them land in this reference.
class HelpDialog final : public QDialog
{
    Q_OBJECT

public:
    // One line of the keyboard reference: the keys a command answers to right
    // now, and the command itself.
    struct ShortcutEntry
    {
        QString keys;
        QString label;
    };

    // The commands that live in one menu, in the order the menu lists them.
    struct ShortcutGroup
    {
        QString title;
        QList<ShortcutEntry> entries;
    };

    enum class Page { Gestures, Shortcuts, Browsing, Marks, Search };

    explicit HelpDialog(const ThemeTokens &tokens, QWidget *parent = nullptr);

    void showPage(Page page);
    void setTheme(const ThemeTokens &tokens);
    // Filled by the window before the page is shown: the keys depend on the
    // profile's overrides, which only the window can resolve.
    void setShortcuts(const QList<ShortcutGroup> &groups);

private:
    QWidget *buildGesturesPage();
    QWidget *buildShortcutsPage();
    QWidget *buildBrowsingPage();
    QWidget *buildMarksPage();
    QWidget *buildSearchPage();

    ThemeTokens tokens_;
    QTabWidget *tabs_ = nullptr;
    QWidget *gestures_ = nullptr;
    QWidget *shortcuts_ = nullptr;
    QVBoxLayout *shortcutRows_ = nullptr;
    QWidget *browsing_ = nullptr;
    QWidget *marks_ = nullptr;
    QWidget *search_ = nullptr;
    // The legend paints the same marks the table does, so it repaints when the
    // palette changes instead of caching a copy of the old colours.
    QList<MarkSwatch *> swatches_;
};

} // namespace somium
