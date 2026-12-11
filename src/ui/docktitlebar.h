#pragma once

#include "ui/theme.h"

#include <QColor>
#include <QWidget>

class QDockWidget;
class QLabel;
class QToolButton;

namespace somium {

// The dock header drawn in the application's own language. The themed sheet
// hides the platform title buttons, and a borderless window leaves a floating
// dock with no reachable close or float control, so each dock carries its own
// header with both affordances. Drag and double-click still reach the dock
// through the usual mouse propagation.
class DockTitleBar final : public QWidget
{
    Q_OBJECT

public:
    explicit DockTitleBar(QDockWidget *dock);

    void applyTheme(const ThemeTokens &tokens);

protected:
    bool event(QEvent *event) override;

private:
    void syncFloatButton();

    QDockWidget *dock_;
    QLabel *title_;
    QToolButton *floatButton_;
    QToolButton *closeButton_;
    QColor ink_;
};

} // namespace somium
