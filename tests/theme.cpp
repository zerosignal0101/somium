#include "ui/theme.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <cmath>

using namespace Qt::StringLiterals;

namespace {

double contrast(const QColor &foreground, const QColor &background)
{
    const auto luminance = [](const QColor &color) {
        const auto linear = [](double value) {
            return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF()) + 0.0722 * linear(color.blueF());
    };
    const auto first = luminance(foreground);
    const auto second = luminance(background);
    return (qMax(first, second) + 0.05) / (qMin(first, second) + 0.05);
}

bool checkPalette(const QPalette &palette)
{
    for (const auto group : {QPalette::Active, QPalette::Inactive}) {
        for (const auto &[foreground, background] : {
                 std::pair{QPalette::Text, QPalette::Base},
                 std::pair{QPalette::Text, QPalette::AlternateBase},
                 std::pair{QPalette::WindowText, QPalette::Window},
                 std::pair{QPalette::ButtonText, QPalette::Button},
                 std::pair{QPalette::HighlightedText, QPalette::Highlight}}) {
            if (contrast(palette.color(group, foreground), palette.color(group, background)) < 7)
                return false;
        }
    }
    return true;
}

// The persistent failure surface sits above the workspace with white text, so
// its fill has to clear 4.5:1 against that ink in both built-in palettes.
bool readableErrorBanner(const QString &css)
{
    const auto block = css.indexOf(u"QFrame[role=\"errorBanner\"]"_s);
    if (block < 0)
        return false;
    const auto property = css.indexOf(u"background-color:"_s, block);
    const auto value = css.indexOf(u'#', property);
    if (property < 0 || value < 0)
        return false;
    return contrast(QColor(css.mid(value, 7)), QColor(Qt::white)) >= 4.5;
}

// The error prose is painted on labels that sit on the canvas, the secondary
// surface or an elevated panel, so its tone has to clear all three.
bool readableErrorLabel(const QString &css, const somium::ThemeTokens &tokens)
{
    const auto block = css.indexOf(u"QLabel[role=\"error\"]"_s);
    if (block < 0)
        return false;
    const auto color = css.indexOf(u"color:"_s, block);
    const auto value = css.indexOf(u'#', color);
    if (color < 0 || value < 0)
        return false;
    const QColor ink(css.mid(value, 7));
    for (const auto &surface : {tokens.bgCanvas, tokens.bgSecondary, tokens.bgElevated})
        if (contrast(ink, surface) < 4.5)
            return false;
    return true;
}

bool readableEverywhere(const QColor &ink, const somium::ThemeTokens &tokens)
{
    for (const auto &surface : {tokens.bgCanvas, tokens.bgPrimary, tokens.bgSecondary, tokens.bgElevated,
                                tokens.bgFloating})
        if (contrast(ink, surface) < 4.5)
            return false;
    return true;
}

// Everything the style sheet paints as text or as a control boundary, checked on
// the tokens themselves so an imported pack cannot slip past the palette check.
bool checkTokens(const somium::ThemeTokens &tokens)
{
    if (!readableEverywhere(tokens.textPrimary, tokens) || !readableEverywhere(tokens.textSecondary, tokens)
        || !readableEverywhere(tokens.textMuted, tokens))
        return false;
    for (const auto &brand : {tokens.accentPrimary, tokens.accentAudio, tokens.meterClip}) {
        const auto fill = somium::legibleFill(brand);
        if (contrast(somium::inkOn(fill), fill) < 4.5)
            return false;
    }
    for (const auto &surface : {tokens.bgCanvas, tokens.bgPrimary, tokens.bgSecondary, tokens.bgElevated})
        if (contrast(tokens.borderControl, surface) < 3.0)
            return false;
    return true;
}

} // namespace

int main(int argc, char *argv[])
{
    using namespace somium;
    QCoreApplication app(argc, argv);
    const QTemporaryDir temporary;
    const QDir directory(temporary.path());
    const auto themes = directory.filePath(u"themes"_s);
    QString error;
    const auto light = loadTheme(themes, u"light"_s, error);
    const auto dark = loadTheme(themes, u"dark"_s, error);
    if (!temporary.isValid() || !checkPalette(light.palette) || !checkPalette(dark.palette))
        return 1;
    if (!checkTokens(light.tokens) || !checkTokens(dark.tokens))
        return 1;
    if (dark.tokens.bgCanvas != QColor(0x0E1116) || dark.tokens.bgPrimary != QColor(0x14171C)
        || dark.tokens.textPrimary != QColor(0xE6EAF0) || dark.tokens.accentAudio != QColor(0x2CC9A8)
        || dark.tokens.accentPrimary != QColor(0x3898EC)
        || contrast(dark.tokens.textPrimary, dark.tokens.bgPrimary) < 12.0
        || contrast(dark.tokens.textSecondary, dark.tokens.bgPrimary) < 7.0)
        return 1;
    // The high-contrast sheet is generated rather than stored, and has to hold
    // the same 7:1 floor while keeping its two inks far apart.
    const auto contrastDark = highContrastTheme(true);
    const auto contrastLight = highContrastTheme(false);
    if (contrastDark.name.isEmpty() || contrastLight.name.isEmpty()
        || !checkPalette(contrastDark.palette) || !checkPalette(contrastLight.palette)
        || !checkTokens(contrastDark.tokens) || !checkTokens(contrastLight.tokens)
        || contrast(contrastDark.tokens.textPrimary, contrastDark.tokens.bgCanvas) < 15.0
        || contrast(contrastLight.tokens.textPrimary, contrastLight.tokens.bgCanvas) < 15.0
        || contrast(contrastDark.tokens.rowSelected, contrastDark.tokens.rowHover) < 7.0)
        return 1;
    if (light.tokens.bgCanvas != QColor(0xEAEFF5) || light.tokens.bgPrimary != QColor(0xFFFFFF)
        || light.tokens.textPrimary != QColor(0x151920) || light.tokens.accentAudio != QColor(0x0E8A70)
        || light.tokens.accentPrimary != QColor(0x1668DC)
        || contrast(light.tokens.textPrimary, light.tokens.bgPrimary) < 12.0
        || contrast(light.tokens.textSecondary, light.tokens.bgPrimary) < 7.0)
        return 1;
    const auto darkCss = themeStyleSheet(dark);
    const auto lightCss = themeStyleSheet(light);
    if (darkCss.isEmpty() || darkCss.contains(u"gradient"_s, Qt::CaseInsensitive)
        || !darkCss.contains(u"#14171c"_s, Qt::CaseInsensitive)
        || !readableErrorBanner(darkCss) || !readableErrorBanner(lightCss)
        || !readableErrorLabel(darkCss, dark.tokens) || !readableErrorLabel(lightCss, light.tokens))
        return 1;
    // Every placeholder has to be resolved, and the check box indicator stays
    // unstyled so ControlStyle can draw the mark instead of a colour swap.
    if (darkCss.contains(u'@') || lightCss.contains(u'@')
        || darkCss.contains(u"QCheckBox::indicator"_s) || lightCss.contains(u"QCheckBox::indicator"_s))
        return 1;
    if (contrast(inkOn(legibleFill(dark.tokens.accentPrimary)), legibleFill(dark.tokens.accentPrimary)) < 4.5
        || contrast(inkOn(legibleFill(dark.tokens.meterClip)), legibleFill(dark.tokens.meterClip)) < 4.5)
        return 1;

    const auto source = directory.filePath(u"custom.json"_s);
    const auto save = [&](QByteArrayView contents) {
        QFile file(source);
        return file.open(QIODevice::WriteOnly) && file.write(contents.data(), contents.size()) == contents.size();
    };
    QByteArray bytes = QByteArrayLiteral(R"({
        "version": 1,
        "name": "Sample Theme",
        "colors": {
            "window": "#f0f1f3", "panel": "#ffffff", "alternate": "#f5f6f8", "text": "#151a21",
            "muted": "#4d5765", "selection": "#21486f", "selection_text": "#ffffff",
            "accent": "#114488", "outline": "#7a8796", "marker": "#684b86"
        }
    })");
    if (!save(bytes))
        return 1;
    const auto id = importTheme(themes, source, error);
    const auto imported = loadTheme(themes, id, error);
    if (!error.isEmpty() || imported.name != u"Sample Theme" || imported.palette.color(QPalette::Accent) != QColor(17, 68, 136)
        || availableThemes(themes) != QStringList{u"light"_s, u"dark"_s, id}
        || !checkTokens(imported.tokens) || !imported.tokens.borderControl.isValid())
        return 1;
    // A pack that validates on the legacy palette and then hands the surfaces an
    // unreadable colour through `tokens` must be rejected, not applied.
    const auto withTokens = [&bytes](const char *tokens) {
        auto pack = bytes;
        pack.chop(1);
        return pack + QByteArrayLiteral(", \"tokens\": ") + tokens + QByteArrayLiteral("}");
    };
    error.clear();
    if (!save(withTokens(R"({"text.muted": "#f2f3f5"})")) || !importTheme(themes, source, error).isEmpty()
        || error.isEmpty())
        return 1;
    error.clear();
    if (!save(withTokens(R"({"bg.primary": "#ffffff", "text.primary": "#fbfbfb"})"))
        || !importTheme(themes, source, error).isEmpty() || error.isEmpty())
        return 1;
    error.clear();
    if (!save(withTokens(R"({"border.control": "#f7f8fa"})")) || !importTheme(themes, source, error).isEmpty()
        || error.isEmpty())
        return 1;
    bytes.replace("#151a21", "#ffffff");
    if (!save(bytes) || !importTheme(themes, source, error).isEmpty() || error.isEmpty())
        return 1;
    error.clear();
    return loadTheme(themes, u"../custom"_s, error).name.isEmpty() && !error.isEmpty() ? 0 : 1;
}
