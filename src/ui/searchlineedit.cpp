#include "ui/searchlineedit.h"

#include "ui/icons.h"

#include <QAction>
#include <QApplication>
#include <QFocusEvent>
#include <QInputMethodEvent>
#include <QPainter>
#include <QStyle>
#include <QStyleOptionFrame>
#include <QTextCharFormat>
#include <QTextLayout>
#include <QTimer>
#include <QToolButton>

#include <algorithm>
#include <cmath>

namespace somium {
namespace {

bool isPrefixChar(QChar ch)
{
    return (ch >= u'a' && ch <= u'z') || (ch >= u'A' && ch <= u'Z') || ch == u'_';
}

QList<QTextLayout::FormatRange> syntaxFormats(const QString &text, const ThemeTokens &tokens)
{
    QList<QTextLayout::FormatRange> ranges;
    QTextCharFormat prefixFmt;
    prefixFmt.setForeground(tokens.syntaxPrefix);
    QTextCharFormat opFmt;
    opFmt.setForeground(tokens.syntaxOperator);
    QTextCharFormat parenFmt;
    parenFmt.setForeground(tokens.textMuted);

    const qsizetype n = text.size();
    qsizetype i = 0;
    while (i < n) {
        const QChar ch = text.at(i);
        if (ch.isSpace()) {
            ++i;
            continue;
        }
        if (ch == u'"') {
            ++i;
            while (i < n && text.at(i) != u'"') {
                if (text.at(i) == u'\\' && i + 1 < n)
                    ++i;
                ++i;
            }
            if (i < n)
                ++i;
            continue;
        }
        if (ch == u'(' || ch == u')') {
            ranges.append({static_cast<int>(i), 1, parenFmt});
            ++i;
            continue;
        }
        if (ch == u'|') {
            ranges.append({static_cast<int>(i), 1, opFmt});
            ++i;
            continue;
        }
        if (ch == u'-') {
            const bool tokenStart = i == 0 || text.at(i - 1).isSpace() || text.at(i - 1) == u'(' || text.at(i - 1) == u'|';
            if (tokenStart && i + 1 < n && !text.at(i + 1).isSpace()) {
                ranges.append({static_cast<int>(i), 1, opFmt});
                ++i;
                continue;
            }
        }
        // Check for field prefix like desc:, hz:, dur:, lossless:
        if (isPrefixChar(ch)) {
            qsizetype j = i;
            while (j < n && isPrefixChar(text.at(j)))
                ++j;
            if (j < n && text.at(j) == u':') {
                ranges.append({static_cast<int>(i), static_cast<int>(j - i + 1), prefixFmt});
                i = j + 1;
                // Optional comparison operator immediately after field: (>=, <=, >, <)
                if (i < n && (text.at(i) == u'>' || text.at(i) == u'<')) {
                    const int opLen = (i + 1 < n && text.at(i + 1) == u'=') ? 2 : 1;
                    ranges.append({static_cast<int>(i), opLen, opFmt});
                    i += opLen;
                }
                continue;
            }
        }
        // Range operator ".." inside a field value token (e.g. dur:1s..5s)
        if (ch == u'.' && i + 1 < n && text.at(i + 1) == u'.') {
            ranges.append({static_cast<int>(i), 2, opFmt});
            i += 2;
            continue;
        }
        ++i;
    }
    return ranges;
}

} // namespace

SearchLineEdit::SearchLineEdit(QWidget *parent)
    : QLineEdit(parent),
      blinkTimer_(new QTimer(this))
{
    searchIcon_ = addAction(uiIcon(UiIcon::Search, QColor(0x74, 0x80, 0x91), 14), QLineEdit::LeadingPosition);
    connect(blinkTimer_, &QTimer::timeout, this, [this] {
        cursorVisible_ = !cursorVisible_;
        update();
    });
    connect(this, &QLineEdit::cursorPositionChanged, this, &SearchLineEdit::resetCursorBlink);
    connect(this, &QLineEdit::textChanged, this, &SearchLineEdit::resetCursorBlink);
}

void SearchLineEdit::setTheme(const ThemeTokens &tokens)
{
    theme_ = tokens;
    textOrigin_ = -1;
    if (searchIcon_)
        searchIcon_->setIcon(uiIcon(UiIcon::Search, tokens.textMuted, 14));
    update();
}

void SearchLineEdit::resetCursorBlink()
{
    cursorVisible_ = true;
    const int flash = QApplication::cursorFlashTime();
    if (hasFocus() && flash > 0)
        blinkTimer_->start(flash / 2);
    update();
}

void SearchLineEdit::focusInEvent(QFocusEvent *event)
{
    QLineEdit::focusInEvent(event);
    resetCursorBlink();
}

void SearchLineEdit::focusOutEvent(QFocusEvent *event)
{
    blinkTimer_->stop();
    cursorVisible_ = false;
    QLineEdit::focusOutEvent(event);
    update();
}

void SearchLineEdit::inputMethodEvent(QInputMethodEvent *event)
{
    composing_ = !event->preeditString().isEmpty();
    QLineEdit::inputMethodEvent(event);
}

void SearchLineEdit::paintEvent(QPaintEvent *event)
{
    if (!theme_ || composing_ || text().isEmpty() || echoMode() != QLineEdit::Normal) {
        if (text().isEmpty() && !composing_)
            textOrigin_ = cursorRect().center().x();
        QLineEdit::paintEvent(event);
        return;
    }

    QPainter painter(this);
    QStyleOptionFrame panel;
    initStyleOption(&panel);
    style()->drawPrimitive(QStyle::PE_PanelLineEdit, &panel, &painter, this);

    QRect content = style()->subElementRect(QStyle::SE_LineEditContents, &panel, this);
    const QMargins margins = textMargins();
    content = content.adjusted(margins.left() + 2, margins.top(), -(margins.right() + 2), -margins.bottom());
    // Respect leading/trailing action buttons (search icon, clear button) so text never overlaps them.
    for (auto *button : findChildren<QToolButton *>(QString(), Qt::FindDirectChildrenOnly)) {
        if (!button->isVisible())
            continue;
        const QRect g = button->geometry();
        if (g.center().x() < width() / 2)
            content.setLeft(qMax(content.left(), g.right() + 4));
        else
            content.setRight(qMin(content.right(), g.left() - 4));
    }
    if (content.width() <= 0 || content.height() <= 0)
        return;

    const QString value = text();
    QTextLayout layout(value, font(), painter.device());
    QTextOption option;
    option.setWrapMode(QTextOption::NoWrap);
    layout.setTextOption(option);

    auto formats = syntaxFormats(value, *theme_);
    if (hasSelectedText()) {
        QTextCharFormat selFmt;
        selFmt.setBackground(theme_->rowSelected);
        selFmt.setForeground(theme_->textPrimary);
        formats.append({selectionStart(), static_cast<int>(selectedText().size()), selFmt});
    }
    layout.setFormats(formats);

    layout.beginLayout();
    const auto line = layout.createLine();
    layout.endLayout();
    if (!line.isValid())
        return;

    const qreal cursorAdvance = line.cursorToX(cursorPosition());
    const QRect cRect = cursorRect();
    // The column Qt started the run from. It is measured once while the field
    // is empty, where the caret contributes nothing; recovering it from the
    // caret on every paint wobbled by a pixel, because cursorRect() is whole
    // pixels while the advance is fractional. A field that has scrolled
    // follows the caret instead, since the line moves there by design.
    const qreal caretOrigin = cRect.center().x() - cursorAdvance;
    qreal originX = caretOrigin;
    if (line.naturalTextWidth() <= content.width()) {
        if (textOrigin_ < 0)
            textOrigin_ = std::round(caretOrigin);
        originX = textOrigin_;
    }
    const qreal originY = content.top() + (content.height() - line.height()) / 2.0;

    painter.save();
    painter.setClipRect(content);
    painter.setPen(theme_->textPrimary);
    layout.draw(&painter, QPointF(originX, originY));

    if (hasFocus() && cursorVisible_ && !isReadOnly()) {
        const qreal cx = originX + cursorAdvance;
        painter.fillRect(QRectF(cx, originY + 1.0, 1.5, qMax<qreal>(2.0, line.height() - 2.0)),
                         theme_->textPrimary);
    }
    painter.restore();
}

} // namespace somium
