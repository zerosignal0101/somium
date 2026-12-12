#include "ui/helpdialog.h"

#include "search/searchfields.h"
#include "ui/formatmark.h"
#include "ui/metrics.h"
#include "ui/scanmodehelp.h"

#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QFrame>
#include <QGridLayout>
#include <QLabel>
#include <QPainter>
#include <QScrollArea>
#include <QTabWidget>
#include <QVBoxLayout>

#include <functional>
#include <utility>

namespace somium {
namespace {

struct HelpRow
{
    QString key;
    QString text;
};

struct HelpSection
{
    QString title;
    QString lead;
    QList<HelpRow> rows;
};

QLabel *makeLabel(const QString &text, bool wrap, const char *role = nullptr)
{
    auto *label = new QLabel(text);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(wrap);
    label->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    if (role)
        label->setProperty("role", QLatin1String(role));
    return label;
}

// One scrollable column of titled tables. The reference is longer than any
// window it opens in, and every page is the same shape: a heading, an optional
// sentence that explains why the rows matter, then gesture/answer rows whose
// first column stays wide enough to read as a chord rather than a word.
class SectionPage
{
public:
    SectionPage(QWidget *parent, int firstColumnWidth)
        : scroll_(new QScrollArea(parent)),
          page_(new QWidget(scroll_)),
          firstColumnWidth_(firstColumnWidth)
    {
        scroll_->setWidgetResizable(true);
        scroll_->setFrameShape(QFrame::NoFrame);
        scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        column_ = new QVBoxLayout(page_);
        column_->setContentsMargins(unit(18), unit(14), unit(18), unit(14));
        column_->setSpacing(unit(16));
    }

    QGridLayout *addSection(const QString &title, const QString &lead = {}, int columns = 2)
    {
        auto *block = new QWidget(page_);
        auto *blockColumn = new QVBoxLayout(block);
        blockColumn->setContentsMargins(0, 0, 0, 0);
        blockColumn->setSpacing(unit(6));

        auto *heading = makeLabel(title, false);
        QFont headingFont = heading->font();
        headingFont.setWeight(QFont::DemiBold);
        heading->setFont(headingFont);
        blockColumn->addWidget(heading);
        if (!lead.isEmpty())
            blockColumn->addWidget(makeLabel(lead, true, "secondary"));

        auto *grid = new QGridLayout;
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setHorizontalSpacing(unit(18));
        grid->setVerticalSpacing(unit(6));
        grid->setColumnMinimumWidth(0, unit(firstColumnWidth_));
        for (int column = 1; column < columns; ++column)
            grid->setColumnStretch(column, column == columns - 1 ? 1 : 0);
        blockColumn->addLayout(grid);
        column_->addWidget(block);
        return grid;
    }

    void addRows(const QList<HelpSection> &sections)
    {
        for (const auto &section : sections) {
            auto *grid = addSection(section.title, section.lead);
            int row = 0;
            for (const auto &entry : section.rows) {
                auto *key = makeLabel(entry.key, false);
                QFont keyFont = key->font();
                keyFont.setWeight(QFont::Medium);
                key->setFont(keyFont);
                grid->addWidget(key, row, 0);
                grid->addWidget(makeLabel(entry.text, true, "secondary"), row, 1);
                ++row;
            }
        }
    }

    // A sentence that belongs to the page rather than to any one section.
    void addParagraph(const QString &text)
    {
        column_->addWidget(makeLabel(text, true, "secondary"));
    }

    void finish()
    {
        column_->addStretch(1);
        scroll_->setWidget(page_);
    }

    QWidget *widget() const { return scroll_; }
    QWidget *page() const { return page_; }
    int unit(int base) const { return metrics::scaled(base, page_->font()); }

private:
    QScrollArea *scroll_;
    QWidget *page_;
    QVBoxLayout *column_;
    int firstColumnWidth_;
};

} // namespace

// A legend entry that paints the real mark instead of describing it in words
// the reader has to map back to a row of the table. It lives outside the
// anonymous namespace because the dialog keeps the list of them.
class MarkSwatch final : public QWidget
{
public:
    MarkSwatch(const ThemeTokens *tokens, ChannelTopology topology, FormatCategory category, QWidget *parent)
        : QWidget(parent), tokens_(tokens), topology_(topology), category_(category)
    {
        setFixedSize(metrics::scaled(30, font()), metrics::scaled(26, font()));
        setAccessibleName(QCoreApplication::translate("Help", "%1 %2 mark")
                              .arg(formatCategoryName(category), channelTopologyName(topology)));
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        const QColor paper = tokens_ ? tokens_->bgPrimary : palette().base().color();
        const QColor color = formatMarkColor(category_, tokens_, palette().text().color());
        // The mark is drawn in an 8x8 logical slot; the legend shows it at
        // twice that so the 1 px pattern survives the enlargement.
        const qreal scale = 2.0;
        painter.translate(width() / 2.0, height() / 2.0);
        painter.scale(scale, scale);
        drawFormatMark(&painter, QPoint(0, 0), topology_, category_, color, paper);
    }

private:
    const ThemeTokens *tokens_;
    ChannelTopology topology_;
    FormatCategory category_;
};

HelpDialog::HelpDialog(const ThemeTokens &tokens, QWidget *parent)
    : QDialog(parent)
    , tokens_(tokens)
{
    setWindowTitle(tr("Gestures and Legend"));
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    resize(metrics::scaled(780, font()), metrics::scaled(620, font()));

    auto *layout = new QVBoxLayout(this);
    tabs_ = new QTabWidget(this);
    gestures_ = buildGesturesPage();
    shortcuts_ = buildShortcutsPage();
    browsing_ = buildBrowsingPage();
    marks_ = buildMarksPage();
    search_ = buildSearchPage();
    tabs_->addTab(gestures_, tr("Waveform"));
    tabs_->addTab(shortcuts_, tr("Keys"));
    tabs_->addTab(browsing_, tr("Browsing"));
    tabs_->addTab(marks_, tr("Marks"));
    tabs_->addTab(search_, tr("Search"));
    layout->addWidget(tabs_, 1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

void HelpDialog::showPage(Page page)
{
    QWidget *target = gestures_;
    switch (page) {
    case Page::Gestures: target = gestures_; break;
    case Page::Shortcuts: target = shortcuts_; break;
    case Page::Browsing: target = browsing_; break;
    case Page::Marks: target = marks_; break;
    case Page::Search: target = search_; break;
    }
    tabs_->setCurrentWidget(target);
    show();
    raise();
    activateWindow();
}

void HelpDialog::setShortcuts(const QList<ShortcutGroup> &groups)
{
    // Rebuilt rather than updated in place: the grouping and the chords both
    // come from the window's state at the moment the page is opened.
    while (auto *item = shortcutRows_->takeAt(0)) {
        delete item->widget();
        delete item;
    }

    SectionPage page(shortcuts_, 168);
    page.addParagraph(tr("Every command that answers to a key, with the chords it uses now. A command left "
                         "without a key, and the keys themselves, are changed in Preferences → Shortcuts; "
                         "this page follows those choices. The mouse and table gestures are on the Waveform "
                         "and Browsing tabs."));
    for (const auto &group : groups) {
        if (group.entries.isEmpty())
            continue;
        auto *grid = page.addSection(group.title.isEmpty() ? tr("Commands") : group.title, {}, 2);
        int row = 0;
        for (const auto &entry : group.entries) {
            auto *keys = makeLabel(entry.keys, false);
            QFont keyFont = keys->font();
            keyFont.setWeight(QFont::Medium);
            keys->setFont(keyFont);
            grid->addWidget(keys, row, 0);
            grid->addWidget(makeLabel(entry.label, true, "secondary"), row, 1);
            ++row;
        }
    }
    page.finish();
    shortcutRows_->addWidget(page.widget());
}

void HelpDialog::setTheme(const ThemeTokens &tokens)
{
    tokens_ = tokens;
    for (auto *swatch : std::as_const(swatches_))
        swatch->update();
}

QWidget *HelpDialog::buildGesturesPage()
{
    SectionPage page(this, 178);
    page.addRows({
        {tr("Moving through the file"), {},
         {{tr("Wheel"), tr("Zoom the time axis around the pointer.")},
          {tr("Shift+scroll"), tr("Pan the view. A trackpad's horizontal axis pans without Shift.")},
          {tr("Middle-drag"), tr("Zoom the amplitude axis: drag up to magnify, down to flatten.")},
          {tr("Ctrl+0"), tr("Reset the zoom to the whole file.")},
          {tr("Overview rail"), tr("While zoomed in, drag the window on the rail along the bottom edge to "
                                  "move through the file.")},
          {tr("Alt+Left / Alt+Right"), tr("Jump to the previous or next embedded cue or marker.")}}},
        {tr("Selecting a range"), {},
         {{tr("Shift+drag"), tr("Mark a range across the lanes. A plain drag seeks instead.")},
          {tr("Drag an edge"), tr("Trim the marked range. Its bounds, length and frame count follow in the "
                                  "chip at the bottom-left.")},
          {tr("Shift+right-click"), tr("Clear the range.")},
          {tr("Shift+Space"), tr("Audition the range once, without looping.")},
          {tr("Selection menu"), tr("Restore Previous Selection brings the range back after a clear.")}}},
        {tr("Temporary slices"), {},
         {{tr("Alt+click"), tr("Add a cut point at the pointer.")},
          {tr("Drag a cut line"), tr("Move it.")},
          {tr("Right-click the line, or Delete"), tr("Remove that cut and leave the rest in place.")},
          {tr("Ctrl+Z"), tr("Undo any slice edit.")}}},
        {tr("Loop region"), {},
         {{tr("A and B"), tr("Set the loop start and end at the playhead. Each chip can then be dragged on "
                              "its own.")},
          {tr("Drag the A or B chip"), tr("Move that boundary without moving the other point.")},
          {tr("Selection → Clear Loop Region"), tr("Remove both points.")}}},
        {tr("Extracting audio"), {},
         {{tr("Drag the handle at the selection's lower-right corner"),
           tr("Render the range to WAV and drop it on another application.")},
          {tr("Ctrl+Shift+E"), tr("Quick Crop to a new file; Quick Crop to Folder… chooses where it lands.")},
          {tr("Selection → Export All Slices"), tr("Write one WAV per slice next to the source file.")}}},
    });
    page.finish();
    return page.widget();
}

QWidget *HelpDialog::buildShortcutsPage()
{
    shortcuts_ = new QWidget(this);
    shortcutRows_ = new QVBoxLayout(shortcuts_);
    shortcutRows_->setContentsMargins(0, 0, 0, 0);
    shortcutRows_->setSpacing(0);
    return shortcuts_;
}

QWidget *HelpDialog::buildBrowsingPage()
{
    SectionPage page(this, 178);
    page.addRows({
        {tr("The file table"), {},
         {{tr("Click a row"), tr("Audition it.")},
          {tr("Ctrl+click"), tr("Change the selection without auditioning.")},
          {tr("Double-click"), tr("Restart or start playback. Playback → Double-click to Audition swaps the "
                                  "two mouse behaviours.")},
          {tr("Right-click"), tr("Somium's actions for the row.")},
          {tr("Shift+right-click"), tr("The desktop file manager's own menu for the file, with Open With and "
                                       "the system operations.")},
          {tr("F2 / Delete"), tr("Rename the file, or move it to the system Trash.")},
          {tr("Ctrl+C / Ctrl+V"), tr("Copy and paste files; a paste runs through Batch Targets.")},
          {tr("Drag rows"), tr("Drop them on a Batch Target to copy or convert them.")},
          {tr("Down in the filter field"), tr("Audition the first match. Arrows walk the matches and Tab "
                                              "returns to the field.")}}},
        {tr("Reading the folder"), {},
         {{tr("Include subfolders"), tr("Flattens the tree into one list.")},
          {tr("F5 / Shift+F5 / Ctrl+F5"), tr("Refresh the folder, re-read the selected tags, or rescan "
                                             "folder and metadata together.")},
          {tr("Status bar scan mode"), tr("Chooses what a folder read parses; the three modes are described "
                                          "below.")}}},
        {tr("Folder scan modes"), tr("The status-bar button names the current mode; its menu also pauses or "
                                     "throttles background scans."),
         {{scanModeName(FolderScanMode::Detail), scanModeSummary(FolderScanMode::Detail)},
          {scanModeName(FolderScanMode::Cache), scanModeSummary(FolderScanMode::Cache)},
          {scanModeName(FolderScanMode::Bullet), scanModeSummary(FolderScanMode::Bullet)}}},
        {tr("Columns"), {},
         {{tr("Right-click a column header"), tr("Show or hide columns by group, apply a preset, or open "
                                                 "Manage Columns… to search every field.")},
          {tr("Reset to Default"), tr("Returns the six-column folder layout.")}}},
    });
    page.finish();
    return page.widget();
}

QWidget *HelpDialog::buildMarksPage()
{
    SectionPage page(this, 34);
    const auto addRows = [this](QGridLayout *grid, const QList<std::pair<ChannelTopology, FormatCategory>> &entries,
                                const std::function<QString(ChannelTopology, FormatCategory)> &name,
                                const std::function<QString(ChannelTopology, FormatCategory)> &summary) {
        int row = 0;
        for (const auto &[topology, category] : entries) {
            auto *swatch = new MarkSwatch(&tokens_, topology, category, this);
            swatches_.append(swatch);
            grid->addWidget(swatch, row, 0);
            auto *label = makeLabel(name(topology, category), false);
            QFont labelFont = label->font();
            labelFont.setWeight(QFont::Medium);
            label->setFont(labelFont);
            grid->addWidget(label, row, 1);
            grid->addWidget(makeLabel(summary(topology, category), true, "secondary"), row, 2);
            ++row;
        }
    };

    // Each legend varies one axis and holds the other still, so a reader can
    // tell which half of the mark a row is teaching.
    auto *shapeGrid = page.addSection(tr("The shape is the channel count"),
        tr("Every file name is preceded by a mark. Its silhouette says how many channels the file carries, "
           "so a stem bundle reads differently from a stereo file at a glance."), 3);
    addRows(shapeGrid,
            {{ChannelTopology::Mono, FormatCategory::Lossless},
             {ChannelTopology::Stereo, FormatCategory::Lossless},
             {ChannelTopology::Multichannel, FormatCategory::Lossless},
             {ChannelTopology::Stems, FormatCategory::Lossless},
             {ChannelTopology::Unknown, FormatCategory::Lossless}},
            [](ChannelTopology topology, FormatCategory) { return channelTopologyName(topology); },
            [](ChannelTopology topology, FormatCategory) { return channelTopologySummary(topology); });

    auto *patternGrid = page.addSection(tr("The pattern is the media family"),
        tr("The fill pattern separates the families that a reader who cannot separate the hues would "
           "otherwise have to guess from colour alone."), 3);
    addRows(patternGrid,
            {{ChannelTopology::Stereo, FormatCategory::Lossless},
             {ChannelTopology::Stereo, FormatCategory::Lossy},
             {ChannelTopology::Stereo, FormatCategory::Midi},
             {ChannelTopology::Stereo, FormatCategory::Video},
             {ChannelTopology::Stereo, FormatCategory::Special}},
            [](ChannelTopology, FormatCategory category) { return formatCategoryName(category); },
            [](ChannelTopology, FormatCategory category) { return formatCategorySummary(category); });

    page.addSection(tr("The colour repeats the family"),
        tr("The hue is the same for every file of a family, but it never carries a fact on its own: the "
           "pattern already states it, and a dimmed or offline row drops the colour entirely."), 3);
    page.finish();
    return page.widget();
}

QWidget *HelpDialog::buildSearchPage()
{
    SectionPage page(this, 130);
    auto *fields = page.addSection(tr("Fields"),
        tr("Filter searches the folder on screen; Global (Ctrl+K) searches every indexed folder. Both read "
           "the same query. Type a field name, or press Ctrl+Space inside the field for the whole list."),
        3);
    int row = 0;
    for (const auto &field : searchFields()) {
        auto *prefix = makeLabel(field.prefix, false);
        QFont prefixFont = prefix->font();
        prefixFont.setWeight(QFont::Medium);
        prefix->setFont(prefixFont);
        fields->addWidget(prefix, row, 0);
        fields->addWidget(makeLabel(field.summary, true, "secondary"), row, 1);
        fields->addWidget(makeLabel(field.example, true, "muted"), row, 2);
        ++row;
    }

    auto *operators = page.addSection(tr("A term, a phrase, an exclusion"), {}, 2);
    row = 0;
    for (const auto &entry : searchOperators()) {
        auto *syntax = makeLabel(entry.syntax, false);
        QFont syntaxFont = syntax->font();
        syntaxFont.setWeight(QFont::Medium);
        syntax->setFont(syntaxFont);
        operators->addWidget(syntax, row, 0);
        operators->addWidget(makeLabel(entry.summary, true, "secondary"), row, 1);
        ++row;
    }

    page.addRows({
        {tr("Patterns"),
         tr("A wildcard or a regular expression replaces the plain substring test, so one term can describe a "
            "whole family of names. Both ignore case and match anywhere in the value; the table above has the "
            "shapes, and these are the rules behind them."),
         {{tr("/^laser/"), tr("Add ^ and $ to pin the match to the start or the end of the value.")},
          {tr("\\/"), tr("A slash inside a pattern is written \\/, and the closing slash needs a space, a "
                         "bracket or the end of the query after it.")},
          {tr("length"), tr("Keep patterns to 256 characters or fewer; the matcher also caps its own "
                            "backtracking so one pattern cannot stall a scan.")}}},
        {tr("Near misses"),
         tr("A fuzzy term finds what a typo or a different spelling would otherwise hide."),
         {{tr("distance"), tr("One edit: a missing, an extra or a substituted letter, measured on whole words "
                              "rather than on the raw string.")},
          {tr("count"), tr("3 to 64 characters; shorter terms are rejected so a stray tilde cannot match half "
                           "the folder.")}}},
        {tr("Numbers, comparisons and ranges"),
         tr("Six fields compare numbers instead of text: hz, bits, ch, dur, size and bpm."),
         {{tr("ch:2"), tr("A plain number means exactly that value; hz:48000 is the same as hz:>=48000 hz:<=48000.")},
          {tr("dur:1s..5s"), tr("Two values around .. are an inclusive range; either side may carry its own "
                                "unit, so dur:1s..5000ms works.")},
          {tr("hz · bits · ch · bpm"), tr("hz takes khz. bits, ch and bpm take a plain number.")},
          {tr("dur"), tr("Seconds by default, so dur:5 is five seconds; add ms or min for the other units.")},
          {tr("size"), tr("Bytes by default; kb/mb/gb count 1000s, kib/mib/gib count 1024s, and a bare b is "
                          "the same as nothing.")}}},
    });

    page.addRows({
        {tr("Where the words come from"),
         tr("Bare words are matched against the file name and its tags, never against the folders that hold "
            "the file. Reach for parent: or path: when the folder is what you mean."),
         {{tr("tag:"), tr("Reads user tags and inferred keywords, so tag:bright finds a bright, metallic hit "
                          "whose name never says so.")},
          {tr("has:"), tr("Tests that a field exists at all: has:key, has:desc, has:artist, has:orig, has:tag.")}}},
        {tr("Find Similar Sounds"),
         tr("Similarity search compares acoustic features, so it needs two things: an indexed folder and "
            "Analyze Acoustics switched on in the Index Folders menu."),
         {{tr("Ctrl+Shift+S"), tr("On a selected file. When the index or acoustics are missing, Somium offers "
                                  "to add the folder and analyze it in one step.")},
          {tr("Clear Similarity"), tr("The chip beside Facets drops the similarity filter and returns to the "
                                      "ordinary results.")}}},
    });
    page.finish();
    return page.widget();
}

} // namespace somium
