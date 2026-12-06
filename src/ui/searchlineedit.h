#pragma once

#include "ui/theme.h"

#include <QLineEdit>

#include <optional>

class QAction;
class QTimer;

namespace somium {

class SearchLineEdit final : public QLineEdit
{
    Q_OBJECT

public:
    explicit SearchLineEdit(QWidget *parent = nullptr);

    void setTheme(const ThemeTokens &tokens);

protected:
    void paintEvent(QPaintEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void inputMethodEvent(QInputMethodEvent *event) override;

private:
    void resetCursorBlink();

    std::optional<ThemeTokens> theme_;
    QAction *searchIcon_ = nullptr;
    QTimer *blinkTimer_ = nullptr;
    bool cursorVisible_ = true;
    bool composing_ = false;
};

} // namespace somium
