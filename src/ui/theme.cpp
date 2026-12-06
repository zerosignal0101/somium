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

QColor blend(const QColor &base, const QColor &tint, double ratio)
{
    const auto mix = [ratio](int first, int second) {
        return qBound(0, qRound(first * (1.0 - ratio) + second * ratio), 255);
    };
    return QColor(mix(base.red(), tint.red()), mix(base.green(), tint.green()), mix(base.blue(), tint.blue()));
}

QColor withAlpha(QColor color, int alpha)
{
    color.setAlpha(alpha);
    return color;
}

ThemeTokens darkTokens()
{
    ThemeTokens tokens;
    tokens.dark = true;
    tokens.bgCanvas = QColor(0x0E1116);
    tokens.bgPrimary = QColor(0x14171C);
    tokens.bgSecondary = QColor(0x191D24);
    tokens.bgElevated = QColor(0x20252E);
    tokens.bgFloating = QColor(0x252B36);

    tokens.borderSubtle = QColor(0x232933);
    tokens.borderStrong = QColor(0x2E3643);
    tokens.borderFloating = QColor(0x343D4B);

    tokens.textPrimary = QColor(0xE6EAF0);
    tokens.textSecondary = QColor(0xA6B0BF);
    tokens.textMuted = QColor(0x748091);
    tokens.textDimmed = QColor(0x4E5664);

    tokens.accentPrimary = QColor(0x3898EC);
    tokens.accentAudio = QColor(0x2CC9A8);
    tokens.rowHover = QColor(0x1B2028);
    tokens.rowSelected = QColor(0x1B2A3B);
    tokens.rowPlaying = QColor(0x152524);

    tokens.formatLossless = QColor(0x4DA3FF);
    tokens.formatLossy = QColor(0xEB9034);
    tokens.formatMidi = QColor(0x42B883);
    tokens.formatVideo = QColor(0xAB7DF6);
    tokens.formatSpecial = QColor(0x6E7BF2);

    tokens.wavePeak = QColor(0x3A78B8);
    tokens.waveRms = QColor(0x5CA3E6);
    tokens.waveGrid = QColor(0x262D38);
    tokens.wavePlayhead = QColor(0xFF5A45);
    tokens.wavePlayedFill = withAlpha(tokens.bgCanvas, 120);
    tokens.waveSelectionFill = QColor(56, 152, 236, 46);
    tokens.waveSelectionEdge = QColor(0x4DA3FF);
    tokens.waveDragHandle = QColor(0x3898EC);
    tokens.waveMarker = QColor(0x2CC9A8);
    tokens.waveSlice = QColor(0xF0A030);

    tokens.meterLow = QColor(0x2CC9A8);
    tokens.meterMid = QColor(0x4DA3FF);
    tokens.meterHigh = QColor(0xE5A93B);
    tokens.meterClip = QColor(0xE5484D);

    tokens.syntaxPrefix = QColor(0x4DA3FF);
    tokens.syntaxOperator = QColor(0xEB9034);
    return tokens;
}

ThemeTokens lightTokens()
{
    ThemeTokens tokens;
    tokens.dark = false;
    tokens.bgCanvas = QColor(0xEAEFF5);
    tokens.bgPrimary = QColor(0xFFFFFF);
    tokens.bgSecondary = QColor(0xF4F6F9);
    tokens.bgElevated = QColor(0xEDEFF3);
    tokens.bgFloating = QColor(0xFFFFFF);

    tokens.borderSubtle = QColor(0xE2E7EE);
    tokens.borderStrong = QColor(0xCBD3DF);
    tokens.borderFloating = QColor(0xCBD3DF);

    tokens.textPrimary = QColor(0x151920);
    tokens.textSecondary = QColor(0x434C59);
    tokens.textMuted = QColor(0x667282);
    tokens.textDimmed = QColor(0x9BA5B4);

    tokens.accentPrimary = QColor(0x1668DC);
    tokens.accentAudio = QColor(0x0E8A70);
    tokens.rowHover = QColor(0xF2F5F9);
    tokens.rowSelected = QColor(0xE6F0FC);
    tokens.rowPlaying = QColor(0xE6F7F3);

    tokens.formatLossless = QColor(0x0969DA);
    tokens.formatLossy = QColor(0xC25E00);
    tokens.formatMidi = QColor(0x1A7F4B);
    tokens.formatVideo = QColor(0x783EC7);
    tokens.formatSpecial = QColor(0x434ED1);

    tokens.wavePeak = QColor(0x4A89DC);
    tokens.waveRms = QColor(0x1D62B8);
    tokens.waveGrid = QColor(0xD5DCE6);
    tokens.wavePlayhead = QColor(0xD13A1F);
    tokens.wavePlayedFill = withAlpha(tokens.bgCanvas, 120);
    tokens.waveSelectionFill = QColor(22, 104, 220, 36);
    tokens.waveSelectionEdge = QColor(0x1668DC);
    tokens.waveDragHandle = QColor(0x1668DC);
    tokens.waveMarker = QColor(0x0E8A70);
    tokens.waveSlice = QColor(0xC96F00);

    tokens.meterLow = QColor(0x15967A);
    tokens.meterMid = QColor(0x1668DC);
    tokens.meterHigh = QColor(0xC97A00);
    tokens.meterClip = QColor(0xD92D20);

    tokens.syntaxPrefix = QColor(0x0969DA);
    tokens.syntaxOperator = QColor(0xC25E00);
    return tokens;
}

QPalette makePaletteFromTokens(const ThemeTokens &tokens, const QColor &selectionText)
{
    QPalette palette;
    for (const auto group : {QPalette::Active, QPalette::Inactive, QPalette::Disabled}) {
        const auto text = group == QPalette::Disabled ? tokens.textDimmed : tokens.textPrimary;
        palette.setColor(group, QPalette::Window, tokens.bgSecondary);
        palette.setColor(group, QPalette::WindowText, text);
        palette.setColor(group, QPalette::Base, tokens.bgPrimary);
        palette.setColor(group, QPalette::AlternateBase, tokens.bgSecondary);
        palette.setColor(group, QPalette::Text, text);
        palette.setColor(group, QPalette::Button, tokens.bgElevated);
        palette.setColor(group, QPalette::ButtonText, text);
        palette.setColor(group, QPalette::ToolTipBase, tokens.bgFloating);
        palette.setColor(group, QPalette::ToolTipText, tokens.textPrimary);
        palette.setColor(group, QPalette::Highlight, tokens.rowSelected);
        palette.setColor(group, QPalette::HighlightedText, selectionText);
        palette.setColor(group, QPalette::PlaceholderText, tokens.textMuted);
        palette.setColor(group, QPalette::Accent, tokens.accentPrimary);
        palette.setColor(group, QPalette::Link, tokens.accentPrimary);
        palette.setColor(group, QPalette::LinkVisited, tokens.waveSlice);
        palette.setColor(group, QPalette::Mid, tokens.borderStrong);
        palette.setColor(group, QPalette::Midlight, tokens.borderSubtle);
        palette.setColor(group, QPalette::Light, tokens.bgElevated);
        palette.setColor(group, QPalette::Dark, tokens.borderStrong);
        palette.setColor(group, QPalette::Shadow, tokens.bgCanvas);
        palette.setColor(group, QPalette::BrightText, selectionText);
    }
    return palette;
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

ThemeTokens tokensFromLegacy(const PaletteColors &colors)
{
    const auto &[window, panel, alternate, text, muted, selection, selectionText, accent, outline, marker] = colors;
    Q_UNUSED(selectionText);
    const bool isDark = luminance(panel) < 0.25;
    ThemeTokens tokens = isDark ? darkTokens() : lightTokens();
    tokens.dark = isDark;
    tokens.bgCanvas = isDark ? panel.darker(118) : blend(window, outline, 0.14);
    tokens.bgPrimary = panel;
    tokens.bgSecondary = window;
    tokens.bgElevated = alternate;
    tokens.bgFloating = isDark ? alternate.lighter(110) : panel;
    tokens.borderSubtle = blend(panel, outline, 0.35);
    tokens.borderStrong = outline;
    tokens.borderFloating = outline;
    tokens.textPrimary = text;
    tokens.textSecondary = blend(text, muted, 0.45);
    tokens.textMuted = muted;
    tokens.textDimmed = blend(muted, panel, 0.45);
    tokens.accentPrimary = accent;
    tokens.rowHover = blend(panel, alternate, 0.65);
    tokens.rowSelected = selection;
    tokens.rowPlaying = blend(panel, tokens.accentAudio, isDark ? 0.14 : 0.10);
    tokens.wavePeak = accent;
    tokens.waveRms = isDark ? accent.lighter(120) : accent.darker(120);
    tokens.waveGrid = tokens.borderSubtle;
    // The playhead keeps a warm hue that no theme can recolour into the
    // waveform, so it stays identifiable on imported theme packs too.
    tokens.wavePlayhead = isDark ? QColor(0xFF5A45) : QColor(0xD13A1F);
    tokens.wavePlayedFill = withAlpha(tokens.bgCanvas, 120);
    tokens.waveSelectionFill = withAlpha(accent, isDark ? 46 : 36);
    tokens.waveSelectionEdge = accent;
    tokens.waveDragHandle = accent;
    tokens.waveSlice = marker;
    return tokens;
}

ThemePack builtIn(bool dark)
{
    const auto tokens = dark ? darkTokens() : lightTokens();
    const auto name = dark ? tr("Studio Slate Dark") : tr("Paper Steel Light");
    return {name, makePaletteFromTokens(tokens, tokens.textPrimary), tokens};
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

void applyOptionalTokenOverrides(const QJsonObject &overrides, ThemeTokens &tokens)
{
    static const QRegularExpression rgb(u"\\A#[0-9A-Fa-f]{6}\\z"_s);
    const auto setColor = [&](const QString &key, QColor &target) {
        const auto value = overrides.value(key).toString();
        if (rgb.match(value).hasMatch())
            target = QColor(value);
    };
    setColor(u"bg.canvas"_s, tokens.bgCanvas);
    setColor(u"bg.primary"_s, tokens.bgPrimary);
    setColor(u"bg.secondary"_s, tokens.bgSecondary);
    setColor(u"bg.elevated"_s, tokens.bgElevated);
    setColor(u"bg.floating"_s, tokens.bgFloating);
    setColor(u"border.subtle"_s, tokens.borderSubtle);
    setColor(u"border.strong"_s, tokens.borderStrong);
    setColor(u"border.floating"_s, tokens.borderFloating);
    setColor(u"text.primary"_s, tokens.textPrimary);
    setColor(u"text.secondary"_s, tokens.textSecondary);
    setColor(u"text.muted"_s, tokens.textMuted);
    setColor(u"text.dimmed"_s, tokens.textDimmed);
    setColor(u"accent.primary"_s, tokens.accentPrimary);
    setColor(u"accent.audio"_s, tokens.accentAudio);
    setColor(u"row.hover"_s, tokens.rowHover);
    setColor(u"row.selected"_s, tokens.rowSelected);
    setColor(u"row.playing"_s, tokens.rowPlaying);
    setColor(u"format.lossless"_s, tokens.formatLossless);
    setColor(u"format.lossy"_s, tokens.formatLossy);
    setColor(u"format.midi"_s, tokens.formatMidi);
    setColor(u"format.video"_s, tokens.formatVideo);
    setColor(u"format.special"_s, tokens.formatSpecial);
    setColor(u"wave.peak"_s, tokens.wavePeak);
    setColor(u"wave.rms"_s, tokens.waveRms);
    setColor(u"wave.grid"_s, tokens.waveGrid);
    setColor(u"wave.playhead"_s, tokens.wavePlayhead);
    setColor(u"wave.selection_edge"_s, tokens.waveSelectionEdge);
    setColor(u"wave.drag_handle"_s, tokens.waveDragHandle);
    setColor(u"wave.marker"_s, tokens.waveMarker);
    setColor(u"wave.slice"_s, tokens.waveSlice);
    setColor(u"meter.low"_s, tokens.meterLow);
    setColor(u"meter.mid"_s, tokens.meterMid);
    setColor(u"meter.high"_s, tokens.meterHigh);
    setColor(u"meter.clip"_s, tokens.meterClip);
    setColor(u"syntax.prefix"_s, tokens.syntaxPrefix);
    setColor(u"syntax.operator"_s, tokens.syntaxOperator);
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
    auto tokens = tokensFromLegacy(colors);
    if (data.value(u"tokens"_s).isObject())
        applyOptionalTokenOverrides(data.value(u"tokens"_s).toObject(), tokens);
    return {name, makePalette(colors), tokens};
}

QString hex(const QColor &color)
{
    return color.name(QColor::HexRgb);
}

QColor contrastOn(const QColor &background)
{
    return luminance(background) > 0.36 ? QColor(0x0E1116) : QColor(0xFFFFFF);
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

QString themeStyleSheet(const ThemePack &theme)
{
    const auto &t = theme.tokens;
    const auto btnHover = t.dark ? blend(t.bgElevated, t.textPrimary, 0.08) : blend(t.bgElevated, t.textPrimary, 0.05);
    const auto btnPressed = t.dark ? blend(t.bgElevated, t.textPrimary, 0.14) : blend(t.bgElevated, t.textPrimary, 0.10);
    const auto accentText = contrastOn(t.accentPrimary);
    const auto audioText = contrastOn(t.accentAudio);
    const auto clipText = contrastOn(t.meterClip);
    const auto chipBg = blend(t.bgElevated, t.accentPrimary, t.dark ? 0.22 : 0.14);
    const auto chipHover = blend(t.bgElevated, t.accentPrimary, t.dark ? 0.34 : 0.22);
    const auto scrollHandle = t.dark ? blend(t.borderStrong, t.textMuted, 0.35) : blend(t.borderStrong, t.textMuted, 0.25);
    const auto scrollHover = t.textMuted;

    QString css = QStringLiteral(R"QSS(
* {
    outline: none;
}

QMainWindow, QDialog {
    background-color: @bgSecondary;
    color: @textPrimary;
}

QMainWindow::separator {
    background-color: @borderStrong;
    width: 1px;
    height: 1px;
}

QWidget[surface="canvas"] {
    background-color: @bgCanvas;
}
QWidget[surface="primary"] {
    background-color: @bgPrimary;
}
QWidget[surface="secondary"] {
    background-color: @bgSecondary;
}
QWidget[surface="elevated"] {
    background-color: @bgElevated;
}

QFrame[divider="horizontal"] {
    background-color: @borderStrong;
    border: none;
    min-height: 1px;
    max-height: 1px;
}
QFrame[divider="vertical"] {
    background-color: @borderStrong;
    border: none;
    min-width: 1px;
    max-width: 1px;
}
QFrame[divider="subtle-horizontal"] {
    background-color: @borderSubtle;
    border: none;
    min-height: 1px;
    max-height: 1px;
}
QFrame[divider="subtle-vertical"] {
    background-color: @borderSubtle;
    border: none;
    min-width: 1px;
    max-width: 1px;
}

QLabel {
    background: transparent;
    color: @textPrimary;
}
QLabel[role="secondary"] {
    color: @textSecondary;
}
QLabel[role="muted"] {
    color: @textMuted;
}
QLabel[role="error"] {
    color: @meterClip;
}

QMenuBar {
    background-color: @bgSecondary;
    color: @textSecondary;
    border-bottom: 1px solid @borderStrong;
    padding: 0px 4px;
    spacing: 2px;
}
QMenuBar::item {
    background: transparent;
    padding: 4px 8px;
    border-radius: 3px;
}
QMenuBar::item:selected, QMenuBar::item:pressed {
    background-color: @bgElevated;
    color: @textPrimary;
}

QMenu {
    background-color: @bgFloating;
    color: @textPrimary;
    border: 1px solid @borderFloating;
    border-radius: 4px;
    padding: 4px 0px;
}
QMenu::item {
    padding: 5px 24px 5px 12px;
    background: transparent;
}
QMenu::item:selected {
    background-color: @rowSelected;
    color: @textPrimary;
}
QMenu::item:disabled {
    color: @textDimmed;
}
QMenu::separator {
    height: 1px;
    background-color: @borderSubtle;
    margin: 4px 0px;
}
QMenu::indicator {
    width: 14px;
    height: 14px;
    margin-left: 6px;
}

QStatusBar {
    background-color: @bgSecondary;
    color: @textSecondary;
    border-top: 1px solid @borderStrong;
    min-height: 24px;
}
QStatusBar::item {
    border: none;
}

QSplitter::handle {
    background-color: @borderStrong;
}
QSplitter::handle:horizontal {
    width: 1px;
}
QSplitter::handle:vertical {
    height: 1px;
}

QDockWidget {
    background-color: @bgSecondary;
    color: @textPrimary;
    titlebar-close-icon: none;
    titlebar-normal-icon: none;
}
QDockWidget::title {
    background-color: @bgElevated;
    color: @textSecondary;
    border-bottom: 1px solid @borderStrong;
    padding: 5px 10px;
    text-align: left;
    font-weight: 500;
}

QTableView, QTableWidget {
    background-color: @bgPrimary;
    alternate-background-color: @bgPrimary;
    color: @textPrimary;
    border: none;
    border-radius: 0px;
    gridline-color: @borderSubtle;
    selection-background-color: @rowSelected;
    selection-color: @textPrimary;
}
QDockWidget QTableWidget, QDockWidget QListWidget {
    background-color: @bgSecondary;
    alternate-background-color: @bgSecondary;
}
QTreeView, QListWidget {
    background-color: @bgSecondary;
    color: @textPrimary;
    border: none;
    border-radius: 0px;
    selection-background-color: @rowSelected;
    selection-color: @textPrimary;
}
QTreeView::item, QListWidget::item {
    padding: 3px 6px;
    border-radius: 0px;
}
QTreeView::item:hover, QListWidget::item:hover {
    background-color: @rowHover;
}
QTreeView::item:selected, QListWidget::item:selected {
    background-color: @rowSelected;
    color: @textPrimary;
}

QHeaderView {
    background-color: @bgSecondary;
    border: none;
}
QHeaderView::section {
    background-color: @bgSecondary;
    color: @textMuted;
    border: none;
    border-right: 1px solid @borderSubtle;
    border-bottom: 1px solid @borderStrong;
    padding: 4px 8px;
    font-weight: 500;
}
QHeaderView::section:hover {
    background-color: @bgElevated;
    color: @textPrimary;
}
QTableCornerButton::section {
    background-color: @bgSecondary;
    border: none;
    border-bottom: 1px solid @borderStrong;
}

QLineEdit, QPlainTextEdit, QKeySequenceEdit {
    background-color: @bgElevated;
    color: @textPrimary;
    border: 1px solid @borderStrong;
    border-radius: 4px;
    padding: 4px 8px;
    selection-background-color: @rowSelected;
    selection-color: @textPrimary;
}
QLineEdit:focus, QPlainTextEdit:focus, QKeySequenceEdit:focus {
    border: 1px solid @accentPrimary;
}
QLineEdit:disabled, QPlainTextEdit:disabled {
    color: @textDimmed;
    background-color: @bgSecondary;
}
/* The action buttons QLineEdit creates for leading/trailing icons are plain
   hit targets. The generic QToolButton padding/min-height applies to them too
   and inflates them past the text height, which offsets the icon; strip it. */
QLineEdit QToolButton {
    background: transparent;
    border: none;
    padding: 0px;
    min-width: 0px;
    min-height: 0px;
}

QPushButton, QToolButton {
    background-color: @bgElevated;
    color: @textPrimary;
    border: 1px solid @borderStrong;
    border-radius: 3px;
    padding: 4px 9px;
    min-height: 18px;
}
QPushButton:hover, QToolButton:hover {
    background-color: @btnHover;
    border-color: @borderFloating;
}
QPushButton:pressed, QToolButton:pressed {
    background-color: @btnPressed;
}
QPushButton:disabled, QToolButton:disabled {
    color: @textDimmed;
    border-color: @borderSubtle;
}
QPushButton:checked, QToolButton:checked {
    background-color: @accentPrimary;
    color: @accentText;
    border-color: @accentPrimary;
}
QPushButton[accentRole="audio"]:checked, QToolButton[accentRole="audio"]:checked,
QPushButton[accentRole="audio"][active="true"], QToolButton[accentRole="audio"][active="true"] {
    background-color: @accentAudio;
    color: @audioText;
    border-color: @accentAudio;
}
QPushButton[accentRole="danger"]:checked, QToolButton[accentRole="danger"]:checked,
QPushButton[accentRole="danger"][active="true"], QToolButton[accentRole="danger"][active="true"] {
    background-color: @meterClip;
    color: @clipText;
    border-color: @meterClip;
}
QPushButton[flatAction="true"], QToolButton[flatAction="true"] {
    background-color: transparent;
    border: 1px solid transparent;
    color: @textSecondary;
    padding: 3px 6px;
}
QPushButton[flatAction="true"]:hover, QToolButton[flatAction="true"]:hover {
    background-color: @btnHover;
    border-color: @borderSubtle;
    color: @textPrimary;
}
QPushButton[flatAction="true"]:checked, QToolButton[flatAction="true"]:checked {
    background-color: @accentPrimary;
    border-color: @accentPrimary;
    color: @accentText;
}
QToolButton[chip="true"] {
    background-color: @chipBg;
    color: @textPrimary;
    border: 1px solid @accentPrimary;
    border-radius: 3px;
    padding: 2px 7px;
    min-height: 16px;
}
QToolButton[chip="true"]:hover {
    background-color: @chipHover;
}
QPushButton[clipBadge="true"] {
    background-color: @bgCanvas;
    color: @textMuted;
    border: 1px solid @borderSubtle;
    border-radius: 3px;
    padding: 2px 6px;
    min-height: 16px;
    font-weight: 500;
}
QPushButton[clipBadge="true"][clipped="true"] {
    background-color: @meterClip;
    color: @clipText;
    border-color: @meterClip;
}
QToolButton[popupMode="2"] {
    padding-right: 18px;
}
QToolButton::menu-indicator {
    subcontrol-origin: padding;
    subcontrol-position: center right;
    right: 5px;
}

QCheckBox {
    spacing: 6px;
    color: @textSecondary;
}
QCheckBox:hover {
    color: @textPrimary;
}
QCheckBox::indicator {
    width: 14px;
    height: 14px;
    border: 1px solid @borderStrong;
    border-radius: 3px;
    background-color: @bgCanvas;
}
QCheckBox::indicator:hover {
    border-color: @accentPrimary;
}
QCheckBox::indicator:checked {
    background-color: @accentPrimary;
    border-color: @accentPrimary;
}

QComboBox, QSpinBox, QDoubleSpinBox {
    background-color: @bgElevated;
    color: @textPrimary;
    border: 1px solid @borderStrong;
    border-radius: 3px;
    padding: 3px 8px;
    min-height: 18px;
}
QComboBox:hover, QSpinBox:hover, QDoubleSpinBox:hover {
    border-color: @borderFloating;
}
QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus {
    border-color: @accentPrimary;
}
QComboBox::drop-down {
    border: none;
    width: 18px;
}
QComboBox QAbstractItemView {
    background-color: @bgFloating;
    color: @textPrimary;
    border: 1px solid @borderFloating;
    border-radius: 4px;
    selection-background-color: @rowSelected;
    selection-color: @textPrimary;
    padding: 2px 0px;
}

QSlider::groove:horizontal {
    height: 4px;
    background-color: @bgCanvas;
    border: 1px solid @borderSubtle;
    border-radius: 2px;
}
QSlider::sub-page:horizontal {
    background-color: @accentPrimary;
    border: 1px solid @accentPrimary;
    border-radius: 2px;
}
QSlider::handle:horizontal {
    background-color: @textPrimary;
    border: 1px solid @borderStrong;
    width: 10px;
    height: 14px;
    margin: -6px 0px;
    border-radius: 2px;
}
QSlider::handle:horizontal:hover {
    background-color: @accentPrimary;
    border-color: @accentPrimary;
}

QProgressBar {
    background-color: @bgCanvas;
    border: 1px solid @borderStrong;
    border-radius: 2px;
    color: @textPrimary;
    text-align: center;
    min-height: 16px;
}
QProgressBar::chunk {
    background-color: @accentPrimary;
}

QTabWidget::pane {
    background-color: @bgSecondary;
    border: 1px solid @borderStrong;
    border-radius: 0px;
    top: -1px;
}
QTabBar::tab {
    background-color: @bgElevated;
    color: @textSecondary;
    border: 1px solid @borderStrong;
    border-bottom: none;
    padding: 6px 14px;
    margin-right: 2px;
    border-top-left-radius: 3px;
    border-top-right-radius: 3px;
}
QTabBar::tab:selected {
    background-color: @bgSecondary;
    color: @textPrimary;
    border-bottom: 1px solid @bgSecondary;
}
QTabBar::tab:hover:!selected {
    color: @textPrimary;
}

QScrollBar:vertical {
    background-color: transparent;
    width: 10px;
    margin: 0px;
}
QScrollBar::handle:vertical {
    background-color: @scrollHandle;
    min-height: 24px;
    border-radius: 0px;
    margin: 2px;
}
QScrollBar::handle:vertical:hover {
    background-color: @scrollHover;
}
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical,
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical {
    background: none;
    height: 0px;
}
QScrollBar:horizontal {
    background-color: transparent;
    height: 10px;
    margin: 0px;
}
QScrollBar::handle:horizontal {
    background-color: @scrollHandle;
    min-width: 24px;
    border-radius: 0px;
    margin: 2px;
}
QScrollBar::handle:horizontal:hover {
    background-color: @scrollHover;
}
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal,
QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal {
    background: none;
    width: 0px;
}

QToolTip {
    background-color: @bgFloating;
    color: @textPrimary;
    border: 1px solid @borderFloating;
    border-radius: 3px;
    padding: 4px 6px;
}
)QSS");

    const std::array replacements{
        std::pair{QStringLiteral("@bgCanvas"), hex(t.bgCanvas)},
        std::pair{QStringLiteral("@bgPrimary"), hex(t.bgPrimary)},
        std::pair{QStringLiteral("@bgSecondary"), hex(t.bgSecondary)},
        std::pair{QStringLiteral("@bgElevated"), hex(t.bgElevated)},
        std::pair{QStringLiteral("@bgFloating"), hex(t.bgFloating)},
        std::pair{QStringLiteral("@borderSubtle"), hex(t.borderSubtle)},
        std::pair{QStringLiteral("@borderStrong"), hex(t.borderStrong)},
        std::pair{QStringLiteral("@borderFloating"), hex(t.borderFloating)},
        std::pair{QStringLiteral("@textPrimary"), hex(t.textPrimary)},
        std::pair{QStringLiteral("@textSecondary"), hex(t.textSecondary)},
        std::pair{QStringLiteral("@textMuted"), hex(t.textMuted)},
        std::pair{QStringLiteral("@textDimmed"), hex(t.textDimmed)},
        std::pair{QStringLiteral("@accentPrimary"), hex(t.accentPrimary)},
        std::pair{QStringLiteral("@accentAudio"), hex(t.accentAudio)},
        std::pair{QStringLiteral("@rowHover"), hex(t.rowHover)},
        std::pair{QStringLiteral("@rowSelected"), hex(t.rowSelected)},
        std::pair{QStringLiteral("@rowPlaying"), hex(t.rowPlaying)},
        std::pair{QStringLiteral("@meterClip"), hex(t.meterClip)},
        std::pair{QStringLiteral("@btnHover"), hex(btnHover)},
        std::pair{QStringLiteral("@btnPressed"), hex(btnPressed)},
        std::pair{QStringLiteral("@accentText"), hex(accentText)},
        std::pair{QStringLiteral("@audioText"), hex(audioText)},
        std::pair{QStringLiteral("@clipText"), hex(clipText)},
        std::pair{QStringLiteral("@chipBg"), hex(chipBg)},
        std::pair{QStringLiteral("@chipHover"), hex(chipHover)},
        std::pair{QStringLiteral("@scrollHandle"), hex(scrollHandle)},
        std::pair{QStringLiteral("@scrollHover"), hex(scrollHover)},
    };
    for (const auto &[placeholder, value] : replacements)
        css.replace(placeholder, value);
    return css;
}

} // namespace somium
