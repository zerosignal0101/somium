#pragma once

#include "ui/theme.h"

#include <QIcon>
#include <QSet>
#include <QStringList>
#include <QStyledItemDelegate>

namespace somium {

// The folder tree is the one place that shows and edits an index or favorite
// membership, so each member folder carries a small trailing glyph: a stack for
// the global index and a star for favorites. The row text is elided against the
// reserved badge strip, so a long name never runs underneath them.
class FolderBadgeDelegate final : public QStyledItemDelegate
{
public:
    explicit FolderBadgeDelegate(const ThemeTokens *theme, QObject *parent = nullptr);

    void setTheme(const ThemeTokens *theme);
    void setMarkedFolders(const QStringList &indexRoots, const QStringList &favoriteFolders);

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override;

private:
    void rebuildIcons();

    const ThemeTokens *theme_ = nullptr;
    QSet<QString> indexRoots_;
    QSet<QString> favorites_;
    QIcon indexIcon_;
    QIcon favoriteIcon_;
};

} // namespace somium
