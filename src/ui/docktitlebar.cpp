#include "ui/docktitlebar.h"

#include "ui/icons.h"

#include <QDockWidget>
#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPalette>
#include <QToolButton>
#include <QVBoxLayout>

namespace somium {

DockTitleBar::DockTitleBar(QDockWidget *dock)
    : QWidget(dock), dock_(dock)
{
    setProperty("surface", QStringLiteral("elevated"));
    // The sheet's ink arrives with applyTheme; start from the palette so the
    // header never paints a blank button in between.
    ink_ = palette().color(QPalette::ButtonText);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *header = new QHBoxLayout;
    header->setContentsMargins(10, 2, 4, 2);
    header->setSpacing(2);
    title_ = new QLabel(dock->windowTitle(), this);
    title_->setProperty("role", QStringLiteral("secondary"));
    title_->setTextFormat(Qt::PlainText);
    header->addWidget(title_, 1);

    const auto addButton = [this, header](const QString &label) {
        auto *button = new QToolButton(this);
        button->setProperty("flatAction", true);
        button->setAccessibleName(label);
        button->setToolTip(label);
        button->setFocusPolicy(Qt::NoFocus);
        header->addWidget(button);
        return button;
    };
    floatButton_ = addButton(QString{});
    closeButton_ = addButton(tr("Close"));
    connect(closeButton_, &QToolButton::clicked, dock_, &QDockWidget::close);
    connect(floatButton_, &QToolButton::clicked, this, [this] {
        dock_->setFloating(!dock_->isFloating());
        syncFloatButton();
    });
    // A dock that is floated or re-docked from elsewhere - a saved layout, or
    // the platform menu - still has to show the matching affordance.
    connect(dock_, &QDockWidget::topLevelChanged, this, [this](bool) { syncFloatButton(); });

    auto *rule = new QFrame(this);
    rule->setProperty("divider", QStringLiteral("horizontal"));
    layout->addLayout(header);
    layout->addWidget(rule);
    syncFloatButton();
}

void DockTitleBar::applyTheme(const ThemeTokens &tokens)
{
    ink_ = tokens.textSecondary;
    closeButton_->setIcon(uiIcon(UiIcon::Close, ink_, 14));
    syncFloatButton();
}

void DockTitleBar::syncFloatButton()
{
    const bool floating = dock_->isFloating();
    floatButton_->setIcon(uiIcon(floating ? UiIcon::Dock : UiIcon::Float, ink_, 14));
    const auto label = floating ? tr("Dock into the main window") : tr("Float in a separate window");
    floatButton_->setAccessibleName(label);
    floatButton_->setToolTip(label);
}

bool DockTitleBar::event(QEvent *event)
{
    if (event->type() == QEvent::WindowTitleChange)
        title_->setText(dock_->windowTitle());
    return QWidget::event(event);
}

} // namespace somium
