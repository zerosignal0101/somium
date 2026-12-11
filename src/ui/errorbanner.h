#pragma once

#include <QFrame>

class QIcon;
class QLabel;
class QToolButton;

namespace somium {

// A persistent failure surface above the workspace. Status-bar messages time
// out and get replaced by the next routine update, so anything the user has to
// act on lives here until it is dismissed or superseded by another failure.
class ErrorBanner final : public QFrame
{
    Q_OBJECT

public:
    explicit ErrorBanner(QWidget *parent = nullptr);

    void showError(const QString &message);
    void clearError();
    bool hasError() const { return !message_.isEmpty(); }
    void setIcons(const QIcon &alert, const QIcon &close);

signals:
    void dismissed();

private:
    QLabel *icon_;
    QLabel *text_;
    QToolButton *close_;
    QString message_;
};

} // namespace somium
