#pragma once

#include "metadata/filemetadata.h"
#include "ui/theme.h"

#include <QDockWidget>
#include <QFutureWatcher>

#include <optional>

class QTableWidget;
class QTableWidgetItem;
class QTimer;
class QStackedWidget;
class QLabel;

namespace somium {

class Typography;

class MetadataDock final : public QDockWidget
{
    Q_OBJECT

public:
    explicit MetadataDock(const Typography &typography, QString userTagDatabase, QWidget *parent);

    void setTheme(const ThemeTokens &tokens);
    void inspect(const AudioFile *file, TagEncoding encoding, const QString &language, QStringList acousticTags = {},
                 const QList<MetadataField> &cachedFields = {});
    void applyTypography();

signals:
    void editRequested(const QString &path);
    void searchRequested(const QString &filter);
    void statusMessage(const QString &message);

protected:
    bool eventFilter(QObject *object, QEvent *event) override;

private:
    enum class RowAction { None, Copy, Search };

    QTableWidgetItem *addField(const MetadataField &field);
    void appendMediaFields();
    void copyFields(bool valuesOnly);
    void copySingleRow(int row);
    RowAction actionAt(const QPoint &pos, int &row) const;
    QRect actionRect(const QRect &cellRect, RowAction action, bool hasSearch) const;

    const Typography &typography_;
    QString userTagDatabase_;
    std::optional<ThemeTokens> theme_;
    QFutureWatcher<QList<MetadataField>> pendingMetadata_;
    QTableWidget *table_;
    QStackedWidget *pages_;
    QLabel *emptyTitle_ = nullptr;
    QLabel *emptyBody_ = nullptr;
    QAction *edit_;
    QTimer *copiedReset_;
    std::optional<AudioFile> file_;
    TagEncoding encoding_ = TagEncoding::Automatic;
    bool usingCachedFields_ = false;
    QString language_;
    QStringList acousticTags_;
    int hoveredRow_ = -1;
    RowAction hoveredAction_ = RowAction::None;
    int copiedRow_ = -1;

    friend class MetadataRowDelegate;
};

} // namespace somium
