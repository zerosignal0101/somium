#pragma once

#include "metadata/filemetadata.h"

#include <QDockWidget>
#include <QFutureWatcher>

#include <optional>

class QTableWidget;
class QTableWidgetItem;

namespace somium {

class Typography;

class MetadataDock final : public QDockWidget
{
    Q_OBJECT

public:
    explicit MetadataDock(const Typography &typography, QString userTagDatabase, QWidget *parent);

    void inspect(const AudioFile *file, TagEncoding encoding, const QString &language, QStringList acousticTags = {},
                 const QList<MetadataField> &cachedFields = {});
    void applyTypography();

signals:
    void editRequested(const QString &path);
    void searchRequested(const QString &filter);

protected:
    bool eventFilter(QObject *object, QEvent *event) override;

private:
    QTableWidgetItem *addField(const MetadataField &field);
    void appendMediaFields();
    void copyFields(bool valuesOnly);

    const Typography &typography_;
    QString userTagDatabase_;
    QFutureWatcher<QList<MetadataField>> pendingMetadata_;
    QTableWidget *table_;
    QAction *edit_;
    std::optional<AudioFile> file_;
    TagEncoding encoding_ = TagEncoding::Automatic;
    bool usingCachedFields_ = false;
    QString language_;
    QStringList acousticTags_;
};

} // namespace somium
