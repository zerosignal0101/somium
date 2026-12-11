#include "ui/usertagsdialog.h"

#include "storage/usertags.h"

#include <QAbstractItemView>
#include <QRect>

#include <QCheckBox>
#include <QCompleter>
#include <QDialogButtonBox>
#include <QDir>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSet>

#include <algorithm>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace somium {
namespace {

// A plain QCompleter treats the whole line as one prefix. Tags are entered as a
// comma-separated list, so filter on the token around the cursor and insert only
// that token when an entry is chosen.
class TagCompleter final : public QCompleter
{
public:
    explicit TagCompleter(QStringList tags, QObject *parent)
        : QCompleter(std::move(tags), parent)
    {
    }

    QStringList splitPath(const QString &path) const override { return {path}; }
};

std::pair<int, int> tokenRange(const QString &text, int cursor)
{
    const int start = text.lastIndexOf(u',', cursor - 1) + 1;
    int end = text.indexOf(u',', cursor);
    if (end < 0)
        end = int(text.size());
    return {start, end};
}

} // namespace

UserTagsDialog::UserTagsDialog(QWidget *parent, const QString &databasePath, const QStringList &paths)
    : QDialog(parent)
{
    setWindowTitle(tr("Edit User Tags"));
    auto *layout = new QVBoxLayout(this);
    auto *summary = new QLabel(this);
    summary->setWordWrap(true);
    summary->setTextFormat(Qt::PlainText);
    layout->addWidget(summary);

    QString error;
    const auto existing = loadUserTagsForPaths(databasePath, paths, error);
    QStringList shared;
    if (!paths.isEmpty()) {
        const auto first = existing.value(QDir::cleanPath(paths.constFirst()));
        QList<QSet<QString>> folded;
        folded.reserve(paths.size());
        for (const auto &path : paths) {
            QSet<QString> set;
            for (const auto &tag : existing.value(QDir::cleanPath(path)))
                set.insert(tag.toCaseFolded());
            folded.append(set);
        }
        for (const auto &tag : first) {
            const auto value = tag.toCaseFolded();
            if (std::all_of(folded.cbegin(), folded.cend(), [&value](const QSet<QString> &set) {
                    return set.contains(value);
                }))
                shared.append(tag);
        }
    }
    if (paths.size() == 1) {
        summary->setText(shared.isEmpty() ? tr("This file has no user tags yet.")
                                          : tr("Current tags: %1").arg(shared.join(QStringLiteral(", "))));
    } else {
        summary->setText(shared.isEmpty()
                ? tr("%n file(s) selected. They share no user tags yet.", nullptr, int(paths.size()))
                : tr("%n file(s) selected. The field starts with the tags they all share: %1", nullptr, int(paths.size()))
                      .arg(shared.join(QStringLiteral(", "))));
    }

    auto *form = new QFormLayout;
    entry_ = new QLineEdit(this);
    entry_->setPlaceholderText(tr("Separate tags with commas"));
    entry_->setClearButtonEnabled(true);
    entry_->setText(shared.join(QStringLiteral(", ")));
    form->addRow(tr("Tags"), entry_);
    layout->addLayout(form);
    remove_ = new QCheckBox(tr("Remove these tags"), this);
    layout->addWidget(remove_);
    diagnostic_ = new QLabel(this);
    diagnostic_->setWordWrap(true);
    diagnostic_->setTextFormat(Qt::PlainText);
    layout->addWidget(diagnostic_);
    layout->addStretch(1);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, this, &UserTagsDialog::accept);
    layout->addWidget(buttons);
    setMinimumWidth(420);

    if (const auto names = userTagNames(databasePath, error); !names.isEmpty()) {
        auto *completer = new TagCompleter(names, this);
        completer->setWidget(entry_);
        completer->setCaseSensitivity(Qt::CaseInsensitive);
        completer->setFilterMode(Qt::MatchContains);
        completer->setCompletionMode(QCompleter::PopupCompletion);
        completer->setMaxVisibleItems(10);
        connect(entry_, &QLineEdit::textEdited, this, [this, completer](const QString &text) {
            const auto [start, end] = tokenRange(text, entry_->cursorPosition());
            const auto token = text.mid(start, end - start).trimmed();
            if (token.isEmpty()) {
                completer->popup()->hide();
                return;
            }
            completer->setCompletionPrefix(token);
            if (completer->completionCount() == 0) {
                completer->popup()->hide();
                return;
            }
            completer->complete(entry_->rect());
        });
        connect(completer, qOverload<const QString &>(&QCompleter::activated), this, [this](const QString &tag) {
            auto text = entry_->text();
            const auto [start, end] = tokenRange(text, entry_->cursorPosition());
            const bool hasComma = end < text.size();
            auto updated = text.left(start) + tag + (hasComma ? text.mid(end) : QStringLiteral(", "));
            entry_->setText(updated);
            entry_->setCursorPosition(start + tag.size() + (hasComma ? 0 : 2));
        });
    }
    entry_->setFocus();
    entry_->selectAll();
}

void UserTagsDialog::accept()
{
    QString error;
    tags_ = normalizeUserTags(entry_->text().split(u','), error);
    if (tags_.isEmpty()) {
        diagnostic_->setText(error.isEmpty() ? tr("Enter at least one tag.") : error);
        return;
    }
    QDialog::accept();
}

bool UserTagsDialog::removeTags() const
{
    return remove_ && remove_->isChecked();
}

} // namespace somium
