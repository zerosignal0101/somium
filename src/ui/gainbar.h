#pragma once

#include "ui/theme.h"

#include <QWidget>

#include <optional>

namespace somium {

// Horizontal gain fader with deliberately uneven travel: the −12 dB … 0 dB band
// that receives most trims takes up roughly half the bar, while the deep cuts
// below −24 dB are compressed. The filled part is a wide, muted solid bar with
// labelled references for the usual gain positions.
class GainBar final : public QWidget
{
    Q_OBJECT

public:
    explicit GainBar(QWidget *parent = nullptr);

    void setTheme(const ThemeTokens &tokens);
    int value() const;
    void setValue(int decibels);

    QSize sizeHint() const override;

signals:
    void valueChanged(int decibels);

protected:
    void changeEvent(QEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;

private:
    void setValueFromPosition(qreal x);
    qreal trackLeft() const;
    qreal trackWidth() const;

    std::optional<ThemeTokens> theme_;
    int value_ = 0;
    bool dragging_ = false;
};

} // namespace somium
