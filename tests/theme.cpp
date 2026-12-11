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

bool readableStatusError(const QString &css)
{
    const auto block = css.indexOf(u"QStatusBar[status=\"error\"]"_s);
    if (block < 0)
        return false;
    const auto property = css.indexOf(u"background-color:"_s, block);
    const auto value = css.indexOf(u'#', property);
    if (property < 0 || value < 0)
        return false;
    return contrast(QColor(css.mid(value, 7)), QColor(Qt::white)) >= 4.5;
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
    if (dark.tokens.bgCanvas != QColor(0x0E1116) || dark.tokens.bgPrimary != QColor(0x14171C)
        || dark.tokens.textPrimary != QColor(0xE6EAF0) || dark.tokens.accentAudio != QColor(0x2CC9A8)
        || dark.tokens.accentPrimary != QColor(0x3898EC)
        || contrast(dark.tokens.textPrimary, dark.tokens.bgPrimary) < 12.0
        || contrast(dark.tokens.textSecondary, dark.tokens.bgPrimary) < 7.0)
        return 1;
    if (light.tokens.bgCanvas != QColor(0xEAEFF5) || light.tokens.bgPrimary != QColor(0xFFFFFF)
        || light.tokens.textPrimary != QColor(0x151920) || light.tokens.accentAudio != QColor(0x0E8A70)
        || light.tokens.accentPrimary != QColor(0x1668DC)
        || contrast(light.tokens.textPrimary, light.tokens.bgPrimary) < 12.0
        || contrast(light.tokens.textSecondary, light.tokens.bgPrimary) < 7.0)
        return 1;
    const auto darkCss = themeStyleSheet(dark);
    if (darkCss.isEmpty() || darkCss.contains(u"gradient"_s, Qt::CaseInsensitive)
        || !darkCss.contains(u"#14171c"_s, Qt::CaseInsensitive)
        || !readableStatusError(darkCss) || !readableStatusError(themeStyleSheet(light)))
        return 1;
    const auto source = directory.filePath(u"custom.json"_s);
    auto bytes = QByteArrayLiteral(R"({
        "version": 1,
        "name": "Sample Theme",
        "colors": {
            "window": "#f0f1f3", "panel": "#ffffff", "alternate": "#f5f6f8", "text": "#151a21",
            "muted": "#4d5765", "selection": "#21486f", "selection_text": "#ffffff",
            "accent": "#114488", "outline": "#7a8796", "marker": "#684b86"
        }
    })");
    const auto save = [&](QByteArrayView contents) {
        QFile file(source);
        return file.open(QIODevice::WriteOnly) && file.write(contents.data(), contents.size()) == contents.size();
    };
    if (!save(bytes))
        return 1;
    const auto id = importTheme(themes, source, error);
    const auto imported = loadTheme(themes, id, error);
    if (!error.isEmpty() || imported.name != u"Sample Theme" || imported.palette.color(QPalette::Accent) != QColor(17, 68, 136)
        || availableThemes(themes) != QStringList{u"light"_s, u"dark"_s, id})
        return 1;
    bytes.replace("#151a21", "#ffffff");
    if (!save(bytes) || !importTheme(themes, source, error).isEmpty() || error.isEmpty())
        return 1;
    error.clear();
    return loadTheme(themes, u"../custom"_s, error).name.isEmpty() && !error.isEmpty() ? 0 : 1;
}
