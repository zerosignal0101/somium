#pragma once

#include "metadata/writeback.h"

#include <QDialog>
#include <QHash>

#include <functional>

class QCheckBox;
class QComboBox;
class QDialogButtonBox;
class QLabel;
class QPlainTextEdit;
class QTabWidget;

namespace somium {

// One container format's share of the selection. Wave, FLAC/Ogg and MP3 accept
// different field sets, so a mixed selection is edited per format instead of
// being refused outright.
struct TagEditTarget
{
    TagFormat format = TagFormat::Unsupported;
    QStringList paths;
};

class EmbeddedMetadataDialog final : public QDialog
{
    Q_OBJECT

public:
    // Returns the metadata a file already carries, keyed by metadata key, so the
    // dialog can show the value the edit would replace.
    using ValueReader = std::function<QHash<QString, QString>(const QString &path)>;

    EmbeddedMetadataDialog(QWidget *parent, QList<TagEditTarget> targets, ValueReader reader,
                           int skippedFiles = 0);

    QList<TagWriteGroup> edits() const { return edits_; }
    bool keepBackup() const;

protected:
    void accept() override;

private:
    struct Page
    {
        TagFormat format = TagFormat::Unsupported;
        QStringList paths;
        QComboBox *field = nullptr;
        QPlainTextEdit *value = nullptr;
        QCheckBox *clear = nullptr;
        QLabel *hint = nullptr;
        QLabel *diagnostic = nullptr;
        bool dirty = false;
    };

    void buildPage(Page &page, QWidget *parent, int index);
    void loadCurrentValues();
    void refreshPreview(int index);
    void refreshAllPreviews();
    void syncSaveState();
    bool currentValue(const Page &page, TagField field, QString &value, int &known, int &distinct) const;

    ValueReader reader_;
    QHash<QString, QHash<QString, QString>> current_;
    QList<Page> pages_;
    QTabWidget *tabs_ = nullptr;
    QDialogButtonBox *buttons_ = nullptr;
    QCheckBox *backup_ = nullptr;
    QLabel *diagnostic_ = nullptr;
    QList<TagWriteGroup> edits_;
    bool valuesLoaded_ = false;
};

} // namespace somium
