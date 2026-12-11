#include "ui/contenteditdialog.h"

#include <QtConcurrent/QtConcurrentRun>

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSet>
#include <QTabBar>
#include <QTabWidget>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace somium {
namespace {

// Reading a tag header is cheap, but a selection can hold thousands of files.
// Preview the value from the first files of each format and say so in the hint
// rather than blocking the dialog on the whole selection.
constexpr qsizetype previewLimit = 64;

using TagValues = QHash<QString, QHash<QString, QString>>;

QString formatLabel(TagFormat format)
{
    switch (format) {
    case TagFormat::Wave:
        return u"WAV / BWF"_s;
    case TagFormat::Flac:
        return u"FLAC"_s;
    case TagFormat::Ogg:
        return u"Ogg / Opus"_s;
    case TagFormat::Mp3:
        return u"MP3"_s;
    case TagFormat::Unsupported:
        break;
    }
    return {};
}

} // namespace

EmbeddedMetadataDialog::EmbeddedMetadataDialog(QWidget *parent, QList<TagEditTarget> targets, ValueReader reader,
                                               int skippedFiles)
    : QDialog(parent), reader_(std::move(reader))
{
    setWindowTitle(tr("Edit Embedded Metadata"));
    auto *layout = new QVBoxLayout(this);
    auto *summary = new QLabel(this);
    summary->setWordWrap(true);
    summary->setTextFormat(Qt::PlainText);
    qsizetype total = 0;
    for (const auto &target : targets)
        total += target.paths.size();
    QString text = tr("Editing %n file(s).", nullptr, int(total));
    if (targets.size() > 1)
        text += u' ' + tr("Each format is edited on its own tab.");
    if (skippedFiles > 0)
        text += u' ' + tr("%n selected file(s) cannot store embedded tags and will be skipped.", nullptr, skippedFiles);
    summary->setText(text);
    layout->addWidget(summary);

    tabs_ = new QTabWidget(this);
    pages_.reserve(targets.size());
    for (const auto &target : targets) {
        Page page;
        page.format = target.format;
        page.paths = target.paths;
        auto *container = new QWidget(tabs_);
        buildPage(page, container, int(pages_.size()));
        tabs_->addTab(container, tr("%1 · %n file(s)", nullptr, int(page.paths.size())).arg(formatLabel(page.format)));
        pages_.append(page);
    }
    if (pages_.size() < 2)
        tabs_->tabBar()->hide();
    layout->addWidget(tabs_, 1);

    backup_ = new QCheckBox(tr("Keep an original backup beside each file"), this);
    backup_->setChecked(true);
    layout->addWidget(backup_);
    diagnostic_ = new QLabel(this);
    diagnostic_->setWordWrap(true);
    diagnostic_->setTextFormat(Qt::PlainText);
    layout->addWidget(diagnostic_);
    buttons_ = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    connect(buttons_, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons_, &QDialogButtonBox::accepted, this, &EmbeddedMetadataDialog::accept);
    layout->addWidget(buttons_);

    resize(580, 470);
    syncSaveState();
    loadCurrentValues();
}

void EmbeddedMetadataDialog::buildPage(Page &page, QWidget *parent, int index)
{
    auto *layout = new QVBoxLayout(parent);
    auto *form = new QFormLayout;
    page.field = new QComboBox(parent);
    for (const auto &info : writeableTags(page.format))
        page.field->addItem(info.label, int(info.field));
    page.value = new QPlainTextEdit(parent);
    page.value->setTabChangesFocus(true);
    page.value->setMinimumHeight(92);
    page.clear = new QCheckBox(tr("Clear the selected field"), parent);
    form->addRow(tr("Field"), page.field);
    form->addRow(tr("Value"), page.value);
    layout->addLayout(form);
    layout->addWidget(page.clear);
    page.hint = new QLabel(parent);
    page.hint->setWordWrap(true);
    page.hint->setTextFormat(Qt::PlainText);
    page.hint->setProperty("role", QStringLiteral("muted"));
    layout->addWidget(page.hint);
    page.diagnostic = new QLabel(parent);
    page.diagnostic->setWordWrap(true);
    page.diagnostic->setTextFormat(Qt::PlainText);
    layout->addWidget(page.diagnostic);
    layout->addStretch(1);

    connect(page.field, &QComboBox::currentIndexChanged, this, [this, index] {
        auto &target = pages_[index];
        target.dirty = false;
        target.diagnostic->clear();
        {
            const QSignalBlocker block(target.value);
            target.value->clear();
        }
        target.clear->setChecked(false);
        refreshPreview(index);
        syncSaveState();
    });
    connect(page.value, &QPlainTextEdit::textChanged, this, [this, index] {
        auto &target = pages_[index];
        target.dirty = true;
        target.diagnostic->clear();
        syncSaveState();
    });
    connect(page.clear, &QCheckBox::toggled, this, [this, index] {
        pages_[index].diagnostic->clear();
        refreshPreview(index);
        syncSaveState();
    });
}

void EmbeddedMetadataDialog::loadCurrentValues()
{
    QStringList paths;
    QSet<QString> seen;
    for (const auto &page : std::as_const(pages_)) {
        qsizetype taken = 0;
        for (const auto &path : page.paths) {
            if (taken >= previewLimit)
                break;
            if (seen.contains(path))
                continue;
            seen.insert(path);
            paths.append(path);
            ++taken;
        }
    }
    if (paths.isEmpty()) {
        valuesLoaded_ = true;
        refreshAllPreviews();
        return;
    }
    auto *watcher = new QFutureWatcher<TagValues>(this);
    connect(watcher, &QFutureWatcher<TagValues>::finished, this, [this, watcher] {
        current_ = watcher->result();
        valuesLoaded_ = true;
        watcher->deleteLater();
        refreshAllPreviews();
        syncSaveState();
    });
    watcher->setFuture(QtConcurrent::run([reader = reader_, paths] {
        TagValues values;
        for (const auto &path : paths)
            values.insert(path, reader(path));
        return values;
    }));
}

bool EmbeddedMetadataDialog::currentValue(const Page &page, TagField field, QString &value, int &known,
                                          int &distinct) const
{
    known = 0;
    QSet<QString> values;
    for (const auto &path : page.paths) {
        const auto entry = current_.constFind(path);
        if (entry == current_.cend())
            continue;
        ++known;
        QString text;
        for (const auto &key : tagFieldKeys(field)) {
            const auto found = entry->constFind(key);
            if (found != entry->cend() && !found->isEmpty()) {
                text = *found;
                break;
            }
        }
        values.insert(text);
    }
    distinct = int(values.size());
    value = distinct == 1 && known > 0 ? *values.cbegin() : QString{};
    return known > 0;
}

void EmbeddedMetadataDialog::refreshPreview(int index)
{
    auto &page = pages_[index];
    const auto field = static_cast<TagField>(page.field->currentData().toInt());
    if (page.clear->isChecked()) {
        page.hint->setText(tr("The field will be cleared in %n selected file(s).", nullptr, int(page.paths.size())));
        return;
    }
    if (page.dirty) {
        page.hint->clear();
        return;
    }
    const QSignalBlocker block(page.value);
    if (!valuesLoaded_) {
        page.value->clear();
        page.value->setPlaceholderText(tr("Reading current values…"));
        page.hint->clear();
        return;
    }
    QString value;
    int known = 0;
    int distinct = 0;
    if (!currentValue(page, field, value, known, distinct)) {
        page.value->clear();
        page.value->setPlaceholderText(tr("Current values are not shown for this many files"));
        page.hint->setText(tr("Enter a value to replace whatever each file carries."));
        return;
    }
    QString note;
    if (known < page.paths.size())
        note = tr(" Based on the first %n file(s).", nullptr, known);
    if (distinct > 1) {
        page.value->clear();
        page.value->setPlaceholderText(tr("Values differ — enter a value to replace them all"));
        page.hint->setText(tr("The field holds %n different value(s) across %1 file(s).", nullptr, distinct)
                               .arg(page.paths.size()) + note);
    } else if (value.isEmpty()) {
        page.value->clear();
        page.value->setPlaceholderText(tr("The field is empty in every selected file"));
        page.hint->setText(tr("Empty in all %n file(s).", nullptr, int(page.paths.size())) + note);
    } else {
        page.value->setPlainText(value);
        page.hint->setText(tr("The same value in every selected file.") + note);
    }
}

void EmbeddedMetadataDialog::refreshAllPreviews()
{
    for (int index = 0; index < pages_.size(); ++index)
        refreshPreview(index);
}

void EmbeddedMetadataDialog::syncSaveState()
{
    if (!buttons_)
        return;
    bool ready = false;
    for (const auto &page : std::as_const(pages_)) {
        if (page.clear->isChecked() || (page.dirty && !page.value->toPlainText().trimmed().isEmpty())) {
            ready = true;
            break;
        }
    }
    buttons_->button(QDialogButtonBox::Save)->setEnabled(ready);
}

void EmbeddedMetadataDialog::accept()
{
    edits_.clear();
    diagnostic_->clear();
    for (int index = 0; index < pages_.size(); ++index) {
        auto &page = pages_.at(index);
        TagEdits edits;
        const auto field = static_cast<TagField>(page.field->currentData().toInt());
        if (page.clear->isChecked())
            edits.insert(field, QString{});
        else if (page.dirty && !page.value->toPlainText().trimmed().isEmpty())
            edits.insert(field, page.value->toPlainText());
        if (edits.isEmpty())
            continue;
        const auto error = validateTagEdits(page.format, edits);
        if (!error.isEmpty()) {
            tabs_->setCurrentIndex(index);
            page.diagnostic->setText(error);
            return;
        }
        edits_.append({page.format, page.paths, edits});
    }
    if (edits_.isEmpty()) {
        diagnostic_->setText(tr("Change a value or tick “Clear the selected field” to save."));
        return;
    }
    QDialog::accept();
}

bool EmbeddedMetadataDialog::keepBackup() const
{
    return backup_ && backup_->isChecked();
}

} // namespace somium
