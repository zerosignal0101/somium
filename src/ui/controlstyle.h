#pragma once

#include "ui/theme.h"

#include <QProxyStyle>

namespace somium {

// Draws the parts of a control that Qt's style sheet cannot recolour from the
// theme: the check box indicator, box and mark together. The style sheet leaves
// QCheckBox::indicator alone so this style paints a real check mark instead of a
// colour-only filled square.
class ControlStyle final : public QProxyStyle
{
public:
    explicit ControlStyle(QStyle *base);

    void setTokens(const ThemeTokens &tokens);

    int pixelMetric(PixelMetric metric, const QStyleOption *option = nullptr,
                    const QWidget *widget = nullptr) const override;
    void drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *painter,
                       const QWidget *widget = nullptr) const override;

private:
    ThemeTokens tokens_;
};

// Installs the style over Fusion once; safe to call again.
void installControlStyle();
// Hands the current theme to the installed style. No-op before installation.
void applyControlStyleTokens(const ThemeTokens &tokens);

} // namespace somium
