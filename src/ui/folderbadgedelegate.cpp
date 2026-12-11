#include "ui/folderbadgedelegate.h"

#include "ui/icons.h"

#include <QApplication>
#include <QDir>
#include <QFileSystemModel>
#include <QPainter>
#include <QStyle>

namespace somium {
namespace {

constexpr int badgeSize = 12;
constexpr int badgeGap = 2;
constexpr int badgeMargin = 5;

QSet<QString> cleanPaths(const QStringList &paths)
{
    QSet<QString> cleaned;
    for (const auto &path : paths) {
        const auto clean = QDir::cleanPath(path);
        if (!clean.isEmpty())
            cleaned.insert(clean);
    }
    return cleaned;
}

} // namespace

FolderBadgeDelegate::FolderBadgeDelegate(const ThemeTokens *theme, QObject *parent)
    : QStyledItemDelegate(parent),
      theme_(theme)
{
    rebuildIcons();
}

void FolderBadgeDelegate::setTheme(const ThemeTokens *theme)
{
    theme_ = theme;
    rebuildIcons();
}

void FolderBadgeDelegate::rebuildIcons()
{
    const QColor indexColor = theme_ ? theme_->accentAudio : QColor(0x2C, 0xC9, 0xA8);
    const QColor favoriteColor = theme_ ? theme_->accentPrimary : QColor(0x38, 0x98, 0xEC);
    indexIcon_ = uiIcon(UiIcon::Global, indexColor, badgeSize);
    favoriteIcon_ = uiIcon(UiIcon::Favorites, favoriteColor, badgeSize, true);
}

void FolderBadgeDelegate::setMarkedFolders(const QStringList &indexRoots, const QStringList &favoriteFolders)
{
    indexRoots_ = cleanPaths(indexRoots);
    favorites_ = cleanPaths(favoriteFolders);
}

void FolderBadgeDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option,
                                const QModelIndex &index) const
{
    bool indexed = false;
    bool favorite = false;
    if (index.column() == 0) {
        const auto path = index.data(QFileSystemModel::FilePathRole).toString();
        if (!path.isEmpty()) {
            const auto clean = QDir::cleanPath(path);
            indexed = indexRoots_.contains(clean);
            favorite = favorites_.contains(clean);
        }
    }
    if (!indexed && !favorite) {
        QStyledItemDelegate::paint(painter, option, index);
        return;
    }

    const int badges = (indexed ? badgeSize : 0) + (favorite ? badgeSize : 0)
        + (indexed && favorite ? badgeGap : 0);
    const int reserved = badges + 2 * badgeMargin;

    // Paint the whole row through one item pass: the stylesheet draws the
    // selection and hover fill over the rect it receives, so narrowing the
    // rect left the badge strip unfilled. Keep the full rect and elide only
    // the label against the strip instead.
    QStyleOptionViewItem opt = option;
    initStyleOption(&opt, index);
    const QWidget *widget = opt.widget;
    QStyle *style = widget ? widget->style() : QApplication::style();
    const auto textRect = style->subElementRect(QStyle::SE_ItemViewItemText, &opt, widget);
    const int available = opt.rect.right() - reserved - textRect.left();
    if (available > 0)
        opt.text = opt.fontMetrics.elidedText(opt.text, opt.textElideMode, available);
    opt.textElideMode = Qt::ElideNone;
    style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, widget);

    painter->save();
    const int top = option.rect.top() + (option.rect.height() - badgeSize) / 2;
    int right = option.rect.right() - badgeMargin;
    if (favorite) {
        right -= badgeSize;
        favoriteIcon_.paint(painter, QRect(right, top, badgeSize, badgeSize));
        right -= badgeGap;
    }
    if (indexed) {
        right -= badgeSize;
        indexIcon_.paint(painter, QRect(right, top, badgeSize, badgeSize));
    }
    painter->restore();
}

} // namespace somium
