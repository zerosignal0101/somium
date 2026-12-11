#pragma once

#include <QDialog>
#include <QStringList>

class QCheckBox;
class QLabel;
class QLineEdit;

namespace somium {

class UserTagsDialog final : public QDialog
{
    Q_OBJECT

public:
    UserTagsDialog(QWidget *parent, const QString &databasePath, const QStringList &paths);

    QStringList tags() const { return tags_; }
    bool removeTags() const;

private:
    void accept() override;

    QLineEdit *entry_ = nullptr;
    QCheckBox *remove_ = nullptr;
    QLabel *diagnostic_ = nullptr;
    QStringList tags_;
};

} // namespace somium
