#pragma once

#include "ui/theme.h"

#include <QDialog>
#include <QList>

class QTabWidget;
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
    enum class Page { Gestures, Browsing, Marks, Search };

    explicit HelpDialog(const ThemeTokens &tokens, QWidget *parent = nullptr);

    void showPage(Page page);
    void setTheme(const ThemeTokens &tokens);

private:
    QWidget *buildGesturesPage();
    QWidget *buildBrowsingPage();
    QWidget *buildMarksPage();
    QWidget *buildSearchPage();

    ThemeTokens tokens_;
    QTabWidget *tabs_ = nullptr;
    QWidget *gestures_ = nullptr;
    QWidget *browsing_ = nullptr;
    QWidget *marks_ = nullptr;
    QWidget *search_ = nullptr;
    // The legend paints the same marks the table does, so it repaints when the
    // palette changes instead of caching a copy of the old colours.
    QList<MarkSwatch *> swatches_;
};

} // namespace somium
