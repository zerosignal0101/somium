#include "ui/errorbanner.h"

#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QSize>
#include <QToolButton>

namespace somium {

ErrorBanner::ErrorBanner(QWidget *parent)
    : QFrame(parent)
{
    setProperty("role", QStringLiteral("errorBanner"));
    setFrameShape(QFrame::NoFrame);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(10, 6, 6, 6);
    layout->setSpacing(8);
    icon_ = new QLabel(this);
    icon_->setFixedSize(16, 16);
    icon_->setScaledContents(true);
    text_ = new QLabel(this);
    text_->setTextFormat(Qt::PlainText);
    text_->setWordWrap(true);
    text_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    // Long diagnostics wrap instead of widening the frame; the tooltip keeps
    // the untruncated text available to assistive tech and the pointer.
    text_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    close_ = new QToolButton(this);
    close_->setAutoRaise(true);
    close_->setToolButtonStyle(Qt::ToolButtonIconOnly);
    close_->setIconSize(QSize(16, 16));
    // A bare glyph on the danger fill. The generic control rule would give the
    // button an elevated background, which hides the white close mark, so the
    // frame keeps a fixed footprint and the style sheet clears that fill.
    close_->setFixedSize(24, 24);
    close_->setAccessibleName(tr("Dismiss Error"));
    close_->setToolTip(tr("Dismiss"));
    // The row is tall enough for the close target, so pinning the marks to the
    // top would leave them above the single line of prose; share its centre.
    layout->addWidget(icon_, 0, Qt::AlignVCenter);
    layout->addWidget(text_, 1);
    layout->addWidget(close_, 0, Qt::AlignVCenter);
    connect(close_, &QToolButton::clicked, this, [this] {
        clearError();
        emit dismissed();
    });
    hide();
}

void ErrorBanner::showError(const QString &message)
{
    const auto detail = message.trimmed();
    if (detail.isEmpty())
        return;
    message_ = detail;
    text_->setText(detail);
    text_->setToolTip(detail);
    setAccessibleDescription(detail);
    if (!isVisible())
        show();
}

void ErrorBanner::clearError()
{
    message_.clear();
    text_->clear();
    text_->setToolTip({});
    setAccessibleDescription({});
    hide();
}

void ErrorBanner::setIcons(const QIcon &alert, const QIcon &close)
{
    icon_->setPixmap(alert.pixmap(16, 16));
    close_->setIcon(close);
}

} // namespace somium
