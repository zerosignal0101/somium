#pragma once

#include <QList>
#include <QWidget>

class QTimer;

namespace somium {

class ChannelMeter final : public QWidget
{
    Q_OBJECT

public:
    explicit ChannelMeter(QWidget *parent = nullptr);

    void setChannels(int channels);
    void setLevels(const QList<float> &levels);
    void reset();

    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    QList<float> levels_;
    QList<float> peaks_;
    QTimer *decay_;
    int channels_ = 2;
};

} // namespace somium
