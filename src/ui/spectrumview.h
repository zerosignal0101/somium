#pragma once

#include "audio/spectrum.h"
#include "ui/theme.h"

#include <QWidget>

#include <optional>

namespace somium {

class SpectrumView final : public QWidget
{
public:
    explicit SpectrumView(QWidget *parent = nullptr);

    void setTheme(const ThemeTokens &tokens);
    void setSpectrum(SpectrumFrame spectrum);
    void setMusical(bool musical);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;

private:
    QRectF plot() const;
    double upperFrequency() const;

    SpectrumFrame spectrum_;
    std::optional<ThemeTokens> theme_;
    bool musical_ = false;
};

} // namespace somium
