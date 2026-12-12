#pragma once

#include "ui/theme.h"

#include <QList>
#include <QWidget>

#include <optional>

class QTimer;

namespace somium {

class ChannelMeter final : public QWidget
{
    Q_OBJECT

public:
    explicit ChannelMeter(QWidget *parent = nullptr);

    void setTheme(const ThemeTokens &tokens);
    void setChannels(int channels);
    void setLevels(const QList<float> &levels);
    // Skips the decay animation: the bar follows the latest peak exactly and
    // no timer keeps repainting once the sound stops. Used when the desktop or
    // the profile asks for reduced motion.
    void setMotionReduced(bool reduced);
    void reset();
    void resetClip();
    bool clipped() const;

    QSize sizeHint() const override;

signals:
    void clipStateChanged(bool clipped);
    void resetRequested();

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;

private:
    QList<float> levels_;
    QList<float> peaks_;
    QList<bool> clipped_;
    std::optional<ThemeTokens> theme_;
    QTimer *decay_;
    int channels_ = 2;
    bool anyClipped_ = false;
    bool motionReduced_ = false;
};

} // namespace somium
