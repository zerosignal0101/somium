#pragma once

#include "audio/spectrum.h"

#include <QWidget>

namespace somium {

class SpectrumView final : public QWidget
{
public:
    explicit SpectrumView(QWidget *parent = nullptr);

    void setSpectrum(SpectrumFrame spectrum);
    void setMusical(bool musical);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;

private:
    QRectF plot() const;
    double upperFrequency() const;

    SpectrumFrame spectrum_;
    bool musical_ = false;
};

} // namespace somium
