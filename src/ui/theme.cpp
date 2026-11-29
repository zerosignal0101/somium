#include "ui/theme.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>

#include <algorithm>
#include <array>
#include <cmath>

using namespace Qt::StringLiterals;

namespace somium {
namespace {

constexpr qint64 maxThemeBytes = 16 * 1024;
using PaletteColors = std::array<QColor, 10>;
constexpr std::array keys{"window", "panel", "alternate", "text", "muted", "selection", "selection_text",
                          "accent", "outline", "marker"};

QString tr(const char *message)
{
    return QCoreApplication::translate("Theme", message);
}

double luminance(const QColor &color)
{
    const auto linear = [](double channel) {
        return channel <= 0.04045 ? channel / 12.92 : std::pow((channel + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF()) + 0.0722 * linear(color.blueF());
}

double contrast(const QColor &foreground, const QColor &background)
{
    const auto first = luminance(foreground);
    const auto second = luminance(background);
    return (qMax(first, second) + 0.05) / (qMin(first, second) + 0.05);
}

QPalette makePalette(const PaletteColors &colors)
{
    const auto &[window, panel, alternate, text, muted, selection, selectionText, accent, outline, marker] = colors;
    QPalette palette;
    for (const auto group : {QPalette::Active, QPalette::Inactive, QPalette::Disabled}) {
        palette.setColor(group, QPalette::Window, window);
        palette.setColor(group, QPalette::WindowText, text);
        palette.setColor(group, QPalette::Base, panel);
        palette.setColor(group, QPalette::AlternateBase, alternate);
        palette.setColor(group, QPalette::Text, group == QPalette::Disabled ? muted : text);
        palette.setColor(group, QPalette::Button, alternate);
        palette.setColor(group, QPalette::ButtonText, group == QPalette::Disabled ? muted : text);
        palette.setColor(group, QPalette::ToolTipBase, panel);
        palette.setColor(group, QPalette::ToolTipText, text);
        palette.setColor(group, QPalette::Highlight, selection);
        palette.setColor(group, QPalette::HighlightedText, selectionText);
        palette.setColor(group, QPalette::PlaceholderText, muted);
        palette.setColor(group, QPalette::Accent, accent);
        palette.setColor(group, QPalette::Link, accent);
        palette.setColor(group, QPalette::LinkVisited, marker);
        palette.setColor(group, QPalette::Mid, outline);
        palette.setColor(group, QPalette::Midlight, outline.lighter(115));
        palette.setColor(group, QPalette::Light, window.lighter(130));
        palette.setColor(group, QPalette::Dark, outline.darker(125));
        palette.setColor(group, QPalette::Shadow, outline.darker(150));
        palette.setColor(group, QPalette::BrightText, selectionText);
    }
    return palette;
}

ThemePack builtIn(bool dark)
{
    constexpr std::array light{0xf0f1f3, 0xffffff, 0xf5f6f8, 0x151a21, 0x4d5765,
                               0x21486f, 0xffffff, 0x225788, 0x7a8796, 0x684b86};
    constexpr std::array dusk{0x171c23, 0x10141a, 0x1c222a, 0xf1f4f8, 0xaeb8c6,
                              0x91c5ee, 0x102331, 0x8ac5f7, 0x708299, 0xd0a2f0};
    PaletteColors colors;
    const auto &source = dark ? dusk : light;
    std::transform(source.cbegin(), source.cend(), colors.begin(), [](int value) { return QColor::fromRgb(value); });
    return {dark ? tr("Dark") : tr("Light"), makePalette(colors)};
}

QByteArray readTheme(const QString &path, QString &error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() <= 0 || file.size() > maxThemeBytes) {
        error = tr("Could not open the theme pack, or it exceeds 16 KiB.");
        return {};
    }
    return file.read(maxThemeBytes + 1);
}

ThemePack parse(QByteArrayView bytes, QString &error)
{
    if (bytes.isEmpty())
        return {};
    const auto data = QJsonDocument::fromJson(bytes.toByteArray()).object();
    const auto name = data.value(u"name"_s).toString().simplified();
    if (data.value(u"version"_s).toInt() != 1 || name.isEmpty() || name.size() > 80) {
        error = tr("A theme needs version 1 and a name of up to 80 characters.");
        return {};
    }
    const auto palette = data.value(u"colors"_s).toObject();
    static const QRegularExpression rgb(u"\\A#[0-9A-Fa-f]{6}\\z"_s);
    PaletteColors colors;
    for (size_t index = 0; index < keys.size(); ++index) {
        const auto key = QString::fromLatin1(keys[index]);
        const auto value = palette.value(key).toString();
        if (!rgb.match(value).hasMatch()) {
            error = tr("Theme color %1 must use #RRGGBB.").arg(key);
            return {};
        }
        colors[index] = QColor(value);
    }
    const auto &[window, panel, alternate, text, muted, selection, selectionText, accent, outline, marker] = colors;
    if (contrast(text, window) < 4.5 || contrast(text, panel) < 4.5 || contrast(text, alternate) < 4.5
        || contrast(selectionText, selection) < 4.5) {
        error = tr("Theme text must have at least 4.5:1 contrast on window, panel, alternate, and selected backgrounds.");
        return {};
    }
    return {name, makePalette(colors)};
}

} // namespace

QStringList availableThemes(const QString &directory)
{
    QStringList ids{u"light"_s, u"dark"_s};
    const QDir folder(directory);
    for (const auto &file : folder.entryList({u"pack-*.json"_s}, QDir::Files | QDir::NoSymLinks)) {
        QString error;
        const auto id = file.chopped(5);
        if (!loadTheme(directory, id, error).name.isEmpty())
            ids.append(id);
    }
    return ids;
}

ThemePack loadTheme(const QString &directory, const QString &id, QString &error)
{
    if (id == u"light" || id == u"dark")
        return builtIn(id == u"dark");
    static const QRegularExpression identifier(u"\\Apack-[0-9a-f]{24}\\z"_s);
    if (!identifier.match(id).hasMatch()) {
        error = tr("Unknown theme identifier.");
        return {};
    }
    return parse(readTheme(QDir(directory).filePath(id + u".json"_s), error), error);
}

QString importTheme(const QString &directory, const QString &path, QString &error)
{
    const auto bytes = readTheme(path, error);
    if (parse(bytes, error).name.isEmpty())
        return {};
    const auto digest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().first(24);
    const auto id = u"pack-"_s + QString::fromLatin1(digest);
    if (!QDir().mkpath(directory)) {
        error = tr("Could not create the theme directory.");
        return {};
    }
    QSaveFile save(QDir(directory).filePath(id + u".json"_s));
    if (!save.open(QIODevice::WriteOnly) || save.write(bytes) != bytes.size() || !save.commit()) {
        error = tr("Could not save the imported theme. %1").arg(save.errorString());
        return {};
    }
    return id;
}

} // namespace somium
