#include "ui/mainwindow.h"

#include "app/localization.h"
#include "ui/diagnosticsdialog.h"
#include "app/trace.h"
#include "audio/decoder.h"
#include "audio/midifile.h"
#include "audio/playback.h"
#include "metadata/aiffmarkers.h"
#include "metadata/filemetadata.h"
#include "metadata/tagencoding.h"
#include "platform/autostart.h"
#include "platform/appearance.h"
#include "platform/midiinput.h"
#include "platform/filemanager.h"
#include "search/searchfields.h"
#include "storage/usertags.h"
#include "ui/aboutdialog.h"
#include "ui/activitystatus.h"
#include "ui/batchdock.h"
#include "ui/channelmeter.h"
#include "ui/columnmanagerdialog.h"
#include "ui/contenteditdialog.h"
#include "ui/controlstyle.h"
#include "ui/docktitlebar.h"
#include "ui/errorbanner.h"
#include "ui/filefiltermodel.h"
#include "ui/filemodel.h"
#include "ui/folderbadgedelegate.h"
#include "ui/gainbar.h"
#include "ui/helpdialog.h"
#include "ui/icons.h"
#include "ui/metadatadock.h"
#include "ui/metrics.h"
#include "ui/preferencesdialog.h"
#include "ui/scanmodehelp.h"
#include "ui/searchlineedit.h"
#include "ui/spectrumview.h"
#include "ui/textdelegate.h"
#include "ui/theme.h"
#include "ui/timeformat.h"
#include "ui/usertagsdialog.h"
#include "ui/waveformview.h"

#include <QAbstractSpinBox>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QCompleter>
#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QDrag>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QFileSystemWatcher>
#include <QFocusEvent>
#include <QFontMetrics>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHash>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressDialog>
#include <QPushButton>
#include <QRandomGenerator>
#include <QResizeEvent>
#include <QScopedValueRollback>
#include <QSet>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStatusBar>
#include <QSysInfo>
#include <QStyle>
#include <QTextStream>
#include <QStyleHints>
#include <QSystemTrayIcon>
#include <QTableView>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QUndoCommand>
#include <QUndoStack>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QWindow>
#include <QtConcurrentRun>

#include <array>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <utility>

namespace somium {
namespace {

// F5 is the refresh gesture this application promises; the platform may map
// Refresh to more chords (KDE adds Ctrl+R), and those differ per desktop, so
// every surface that needs the set derives it here instead of guessing.
QList<QKeySequence> refreshDefaultKeys()
{
    auto keys = QKeySequence::keyBindings(QKeySequence::Refresh);
    const QKeySequence f5(Qt::Key_F5);
    if (!keys.contains(f5))
        keys.prepend(f5);
    return keys;
}

// One undo step built from two closures. The stack covers waveform slices and
// the settings lists, so each entry can say what it will restore.
class CallbackCommand final : public QUndoCommand
{
public:
    CallbackCommand(const QString &text, std::function<void()> undo, std::function<void()> redo)
        : QUndoCommand(text), undo_(std::move(undo)), redo_(std::move(redo))
    {
    }

    void undo() override { undo_(); }
    void redo() override { redo_(); }

private:
    std::function<void()> undo_;
    std::function<void()> redo_;
};

// QFileSystemModel reports every directory as having children, even when it
// holds no subdirectories, so QTreeView paints a branch indicator that expands
// to nothing. Answer from a cache filled by background probes instead: the tree
// asks once per visible row, and listing a directory here would run a scan on
// the GUI thread, which freezes the window on a sleeping disk or a network
// share. An unknown folder answers "yes" so the arrow shows at once, and the
// row is repainted when the probe settles. Watcher signals drop the cached
// entry so a directory that gains or loses subdirectories updates.
class FolderFileSystemModel final : public QFileSystemModel
{
public:
    explicit FolderFileSystemModel(QObject *parent = nullptr)
        : QFileSystemModel(parent)
    {
        probes_.setMaxThreadCount(2);
        probes_.setExpiryTimeout(-1);
        const auto forget = [this](const QModelIndex &parent, int, int) {
            hasChildrenCache_.remove(filePath(parent));
        };
        connect(this, &QFileSystemModel::rowsInserted, this, forget);
        connect(this, &QFileSystemModel::rowsRemoved, this, forget);
        connect(this, &QFileSystemModel::directoryLoaded, this, [this](const QString &path) {
            const auto item = index(path);
            if (item.isValid())
                hasChildrenCache_.insert(path, rowCount(item) > 0);
        });
    }

    ~FolderFileSystemModel() override
    {
        // A probe only reads a directory, but it can be parked in a mount that
        // never answers, so drain the lane instead of letting it report to a
        // half-destroyed model.
        probes_.clear();
        probes_.waitForDone();
    }

    bool hasChildren(const QModelIndex &parent = QModelIndex()) const override
    {
        if (parent.column() > 0)
            return false;
        if (!parent.isValid())
            return true;
        const QFileInfo info = fileInfo(parent);
        if (!info.isDir())
            return false;
        const auto path = info.absoluteFilePath();
        if (const auto cached = hasChildrenCache_.constFind(path); cached != hasChildrenCache_.cend())
            return *cached;
        const_cast<FolderFileSystemModel *>(this)->probe(path);
        return true;
    }

private:
    void probe(const QString &path)
    {
        if (pending_.contains(path))
            return;
        // The cache holds one bool per visited folder, and the tree is unbounded;
        // a full reset costs a few repaints and keeps the map from growing with
        // every folder the user has ever opened.
        if (hasChildrenCache_.size() > 20000)
            hasChildrenCache_.clear();
        pending_.insert(path);
        auto *watcher = new QFutureWatcher<bool>(this);
        connect(watcher, &QFutureWatcher<bool>::finished, this, [this, watcher, path] {
            pending_.remove(path);
            hasChildrenCache_.insert(path, watcher->result());
            const auto item = index(path);
            if (item.isValid())
                emit dataChanged(item, item);
            watcher->deleteLater();
        });
        watcher->setFuture(QtConcurrent::run(&probes_, [path] {
            return QDirIterator(path, QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System).hasNext();
        }));
    }

    QThreadPool probes_;
    QSet<QString> pending_;
    QHash<QString, bool> hasChildrenCache_;
};

class PitchSpinBox final : public QSpinBox
{
public:
    explicit PitchSpinBox(QWidget *parent) : QSpinBox(parent)
    {
        lineEdit()->installEventFilter(this);
    }

protected:
    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() != Qt::MiddleButton) {
            QSpinBox::mousePressEvent(event);
            return;
        }
        dragStart_ = event->globalPosition().x();
        initialValue_ = value();
        grabMouse();
        event->accept();
    }

    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (object == lineEdit()) {
            if (event->type() == QEvent::MouseButtonPress
                && static_cast<QMouseEvent *>(event)->button() == Qt::MiddleButton) {
                mousePressEvent(static_cast<QMouseEvent *>(event));
                return true;
            }
            if (dragStart_ && event->type() == QEvent::MouseMove) {
                mouseMoveEvent(static_cast<QMouseEvent *>(event));
                return true;
            }
            if (dragStart_ && event->type() == QEvent::MouseButtonRelease
                && static_cast<QMouseEvent *>(event)->button() == Qt::MiddleButton) {
                mouseReleaseEvent(static_cast<QMouseEvent *>(event));
                return true;
            }
        }
        return QSpinBox::eventFilter(object, event);
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (!dragStart_) {
            QSpinBox::mouseMoveEvent(event);
            return;
        }
        setValue(initialValue_ + static_cast<int>((event->globalPosition().x() - *dragStart_) / 5) * singleStep());
        event->accept();
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() != Qt::MiddleButton || !dragStart_) {
            QSpinBox::mouseReleaseEvent(event);
            return;
        }
        dragStart_.reset();
        releaseMouse();
        event->accept();
    }

private:
    std::optional<qreal> dragStart_;
    int initialValue_ = 0;
};

template <typename View>
class FileDragView final : public View
{
public:
    explicit FileDragView(QWidget *parent, std::function<QStringList()> paths)
        : View(parent), paths_(std::move(paths))
    {
    }

protected:
    void startDrag(Qt::DropActions) override
    {
        QList<QUrl> urls;
        for (const auto &path : paths_())
            urls.append(QUrl::fromLocalFile(path));
        if (urls.isEmpty())
            return;
        auto *mime = new QMimeData;
        mime->setUrls(urls);
        auto *drag = new QDrag(this);
        drag->setMimeData(mime);
        drag->exec(Qt::CopyAction);
    }

private:
    std::function<QStringList()> paths_;
};

constexpr int indexPageSize = 500;

// A blank table, canvas or dock is indistinguishable from a broken one. This
// page names what is missing and holds the actions that resolve it; each
// surface fills the copy for the state it is actually in.
class EmptyStatePage final : public QWidget
{
public:
    explicit EmptyStatePage(QWidget *parent, const QString &surface) : QWidget(parent)
    {
        setProperty("surface", surface);
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(24, 20, 24, 20);
        layout->setSpacing(6);
        layout->addStretch(1);
        // The copy spans the pane so the label and its word wrap share one
        // layout item: centring each line inside a narrower label left the
        // block off the page centre, and a nested column then under-measured
        // the wrapped height. The page's own margins keep the line readable.
        title = new QLabel(this);
        title->setProperty("role", QStringLiteral("emptyTitle"));
        title->setAlignment(Qt::AlignCenter);
        body = new QLabel(this);
        body->setProperty("role", QStringLiteral("secondary"));
        body->setAlignment(Qt::AlignCenter);
        body->setWordWrap(true);
        actions = new QHBoxLayout;
        actions->setSpacing(6);
        actions->setAlignment(Qt::AlignCenter);
        layout->addWidget(title);
        layout->addWidget(body);
        layout->addSpacing(4);
        layout->addLayout(actions);
        layout->addStretch(1);
    }

    QLabel *title = nullptr;
    QLabel *body = nullptr;
    QHBoxLayout *actions = nullptr;
};

// Saved folders keep the path exactly as the profile received it, so compare
// cleaned paths: a legacy root stored with a trailing separator still marks and
// toggles the folder the tree actually shows.
bool isFolderIn(const QStringList &folders, const QString &path)
{
    const auto clean = QDir::cleanPath(path);
    return std::any_of(folders.cbegin(), folders.cend(),
                       [&clean](const QString &folder) { return QDir::cleanPath(folder) == clean; });
}

void removeFolder(QStringList &folders, const QString &path)
{
    const auto clean = QDir::cleanPath(path);
    folders.removeIf([&clean](const QString &folder) { return QDir::cleanPath(folder) == clean; });
}

// The facet menu and the chip beside it look the labels up in the MainWindow
// context at run time, so they are marked here where the table is defined.
const auto facetDefinitions = std::to_array<std::pair<const char *, const char *>>({
    {QT_TRANSLATE_NOOP("MainWindow", "Lossless"), "lossless:yes"},
    {QT_TRANSLATE_NOOP("MainWindow", "Lossy"), "lossless:no"},
    {QT_TRANSLATE_NOOP("MainWindow", "Mono"), "ch:1"},
    {QT_TRANSLATE_NOOP("MainWindow", "Stereo"), "ch:2"},
    {QT_TRANSLATE_NOOP("MainWindow", "Multichannel"), "ch:>2"},
    {QT_TRANSLATE_NOOP("MainWindow", "Under 1 second"), "dur:<1s"},
    {QT_TRANSLATE_NOOP("MainWindow", "1–5 seconds"), "dur:1s..5s"},
    {QT_TRANSLATE_NOOP("MainWindow", "Over 5–30 seconds"), "(dur:>5s dur:<=30s)"},
    {QT_TRANSLATE_NOOP("MainWindow", "Over 30 seconds"), "dur:>30s"},
    {QT_TRANSLATE_NOOP("MainWindow", "44.1 kHz"), "hz:44100"},
    {QT_TRANSLATE_NOOP("MainWindow", "48 kHz"), "hz:48000"},
    {QT_TRANSLATE_NOOP("MainWindow", "96 kHz or higher"), "hz:>=96000"},
    {QT_TRANSLATE_NOOP("MainWindow", "Has Description"), "has:desc"},
});

int facetCategory(QStringView clause)
{
    if (clause.startsWith(u"lossless:"))
        return 0;
    if (clause.startsWith(u"ch:"))
        return 1;
    if (clause.startsWith(u"dur:") || clause.startsWith(u"(dur:"))
        return 2;
    if (clause.startsWith(u"hz:"))
        return 3;
    return 4;
}

qsizetype completionStart(QStringView text, qsizetype position)
{
    while (position > 0 && text[position - 1] != u'-' && text[position - 1] != u'('
           && text[position - 1] != u'|' && !text[position - 1].isSpace())
        --position;
    return position;
}

QFrame *makeDivider(Qt::Orientation orientation, QWidget *parent, bool subtle = false)
{
    auto *line = new QFrame(parent);
    line->setFrameShape(QFrame::NoFrame);
    line->setProperty("divider",
        orientation == Qt::Horizontal
            ? (subtle ? QStringLiteral("subtle-horizontal") : QStringLiteral("horizontal"))
            : (subtle ? QStringLiteral("subtle-vertical") : QStringLiteral("vertical")));
    return line;
}

// The browser divider stays a hairline, but its handle is wide enough to grab.
// The sheet leaves this handle transparent and the line is painted here, so the
// grip can grow with the interface font without re-polishing the whole window.
class HairlineSplitterHandle final : public QSplitterHandle
{
public:
    HairlineSplitterHandle(Qt::Orientation orientation, QSplitter *parent)
        : QSplitterHandle(orientation, parent)
    {
        setProperty("hairline", true);
        setAttribute(Qt::WA_Hover);
    }

protected:
    void enterEvent(QEnterEvent *event) override
    {
        hovered_ = true;
        update();
        QSplitterHandle::enterEvent(event);
    }

    void leaveEvent(QEvent *event) override
    {
        hovered_ = false;
        update();
        QSplitterHandle::leaveEvent(event);
    }

    void paintEvent(QPaintEvent *) override
    {
        // One crisp line down the middle of the grip; the surrounding area is
        // transparent so the panes still read as separated by a hairline.
        const QColor line = hovered_ ? palette().color(QPalette::Highlight)
                                     : palette().color(QPalette::Mid);
        QPainter painter(this);
        painter.fillRect(orientation() == Qt::Horizontal
                             ? QRect((width() - 1) / 2, 0, 1, height())
                             : QRect(0, (height() - 1) / 2, width(), 1),
                         line);
    }

private:
    bool hovered_ = false;
};

class HairlineSplitter final : public QSplitter
{
public:
    using QSplitter::QSplitter;

protected:
    QSplitterHandle *createHandle() override
    {
        return new HairlineSplitterHandle(orientation(), this);
    }
};

// A thin grab bar under the visualization. Dragging it changes the canvas
// height, which the window folds into the remembered per-channel height, so
// the next multichannel file opens with the same room per lane.
class CanvasGrip final : public QWidget
{
public:
    explicit CanvasGrip(QWidget *parent) : QWidget(parent)
    {
        applyFontMetrics();
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setCursor(Qt::SplitVCursor);
        setToolTip(tr("Drag to resize the visualization · double-click to reset"));
        setAttribute(Qt::WA_Hover);
    }

    std::function<void(int)> dragged;
    std::function<void()> released;
    std::function<void()> resetRequested;

protected:
    void changeEvent(QEvent *event) override
    {
        QWidget::changeEvent(event);
        if (event->type() == QEvent::FontChange)
            applyFontMetrics();
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        auto color = (hovered_ || dragging_) ? palette().color(QPalette::Highlight)
                                             : palette().color(QPalette::Mid);
        color.setAlpha(hovered_ || dragging_ ? 205 : 120);
        // The band and its capsule follow the interface font so the grab area
        // stays usable when the reader enlarges the text.
        const qreal capsuleHeight = qMax<qreal>(3.0, metrics::scaled(3, font()));
        const qreal width = qMin<qreal>(metrics::scaled(44, font()), this->width() * 0.2);
        const QRectF capsule((this->width() - width) / 2.0, (height() - capsuleHeight) / 2.0,
                             width, capsuleHeight);
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawRoundedRect(capsule, capsuleHeight / 2.0, capsuleHeight / 2.0);
    }

    void enterEvent(QEnterEvent *event) override
    {
        hovered_ = true;
        update();
        QWidget::enterEvent(event);
    }

    void leaveEvent(QEvent *event) override
    {
        hovered_ = false;
        update();
        QWidget::leaveEvent(event);
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() != Qt::LeftButton) {
            QWidget::mousePressEvent(event);
            return;
        }
        // Detect the second click here rather than relying on the platform's
        // double-click event: the first press grabs the mouse for the drag and
        // the synthetic message never reaches this widget.
        const bool doubleClick = lastClick_.isValid()
            && lastClick_.elapsed() <= QApplication::doubleClickInterval()
            && (event->position() - lastClickPos_).manhattanLength() <= QApplication::startDragDistance();
        if (doubleClick) {
            lastClick_.invalidate();
            if (resetRequested)
                resetRequested();
            event->accept();
            return;
        }
        lastClick_.restart();
        lastClickPos_ = event->position();
        dragging_ = true;
        lastY_ = event->globalPosition().y();
        grabMouse();
        update();
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (!dragging_) {
            QWidget::mouseMoveEvent(event);
            return;
        }
        const qreal y = event->globalPosition().y();
        const int delta = qRound(y - lastY_);
        if (delta != 0) {
            lastY_ = y;
            if (dragged)
                dragged(delta);
        }
        event->accept();
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() != Qt::LeftButton || !dragging_) {
            QWidget::mouseReleaseEvent(event);
            return;
        }
        dragging_ = false;
        releaseMouse();
        update();
        if (released)
            released();
        event->accept();
    }

    void mouseDoubleClickEvent(QMouseEvent *event) override
    {
        if (event->button() != Qt::LeftButton) {
            QWidget::mouseDoubleClickEvent(event);
            return;
        }
        lastClick_.invalidate();
        if (resetRequested)
            resetRequested();
        event->accept();
    }

private:
    void applyFontMetrics()
    {
        setFixedHeight(metrics::scaled(7, font()));
    }

    bool hovered_ = false;
    bool dragging_ = false;
    qreal lastY_ = 0;
    QElapsedTimer lastClick_;
    QPointF lastClickPos_;
};

class PhaseCorrelationBar final : public QWidget
{
public:
    explicit PhaseCorrelationBar(QWidget *parent) : QWidget(parent)
    {
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        applyFontMetrics();
    }

    void setTheme(const ThemeTokens &tokens)
    {
        theme_ = tokens;
        update();
    }

    void setReading(double value, QString text)
    {
        value_ = value;
        text_ = std::move(text);
        update();
    }

protected:
    void changeEvent(QEvent *event) override
    {
        QWidget::changeEvent(event);
        if (event->type() == QEvent::FontChange)
            applyFontMetrics();
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        const QColor bg = theme_ ? theme_->bgCanvas : palette().base().color();
        const QColor border = theme_ ? theme_->borderStrong : palette().mid().color();
        const QColor textCol = theme_ ? theme_->textPrimary : palette().text().color();
        const QColor posCol = theme_ ? theme_->accentAudio : QColor(0x2C, 0xC9, 0xA8);
        const QColor negCol = theme_ ? theme_->meterClip : QColor(0xE5, 0x48, 0x4D);

        p.fillRect(rect(), bg);
        p.setPen(border);
        p.setBrush(Qt::NoBrush);
        p.drawRect(rect().adjusted(0, 0, -1, -1));

        const QRect inner = rect().adjusted(1, 1, -1, -1);
        const int midX = inner.left() + inner.width() / 2;
        if (std::isfinite(value_)) {
            const double clamped = qBound(-1.0, value_, 1.0);
            const int span = qRound(std::abs(clamped) * (inner.width() / 2.0));
            if (span > 0) {
                QColor fill = clamped >= 0.0 ? posCol : negCol;
                fill.setAlpha(theme_ && theme_->dark ? 115 : 95);
                if (clamped >= 0.0)
                    p.fillRect(QRect(midX, inner.top(), span, inner.height()), fill);
                else
                    p.fillRect(QRect(midX - span, inner.top(), span, inner.height()), fill);
            }
        }
        p.fillRect(QRect(midX, inner.top(), 1, inner.height()), border);
        p.setPen(textCol);
        p.drawText(inner, Qt::AlignCenter, text_);
    }

private:
    void applyFontMetrics()
    {
        // The reading is centred in the bar, so the bar has to clear its own
        // font box; a fixed 20 px cap clipped the numbers at large sizes.
        const QFontMetrics metrics(font());
        setFixedHeight(qMax(20, metrics.height() + 4));
        setMinimumWidth(qMax(108, metrics.horizontalAdvance(QStringLiteral("+0.99")) + 24));
    }

    std::optional<ThemeTokens> theme_;
    double value_ = std::numeric_limits<double>::quiet_NaN();
    QString text_ = QStringLiteral("—");
};

} // namespace

// The directory strip carries a breadcrumb instead of one long path string:
// each ancestor is its own segment, the leading ones fold into an ellipsis when
// the path is wider than the strip, and the empty tail - or a double click -
// hands the whole path back to an inline editor. The editor is the window's
// folder field, so typing a path keeps working from the same place.
class BreadcrumbBar final : public QWidget
{
public:
    explicit BreadcrumbBar(QWidget *parent)
        : QWidget(parent)
    {
        setObjectName(QStringLiteral("breadcrumbBar"));
        setAccessibleName(tr("Folder path"));
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setMouseTracking(true);
        applyFontMetrics();

        editor_ = new QLineEdit(this);
        editor_->setAccessibleName(tr("Folder path"));
        editor_->hide();
        connect(editor_, &QLineEdit::returnPressed, this, [this] {
            const auto text = editor_->text().trimmed();
            hideEditor();
            if (!text.isEmpty() && activated)
                activated(text);
        });
        connect(editor_, &QLineEdit::editingFinished, this, [this] { hideEditor(); });
        editor_->installEventFilter(this);
    }

    void setTheme(const ThemeTokens &tokens)
    {
        theme_ = tokens;
        update();
    }

    QLineEdit *editor() const { return editor_; }

    void setPath(const QString &path)
    {
        path_ = path;
        setToolTip(path);
        if (editor_->isVisible())
            editor_->setText(path);
        rebuild();
        update();
    }

    void beginEditing()
    {
        if (path_.isEmpty() || editor_->isVisible())
            return;
        editor_->setText(path_);
        editor_->setGeometry(rect().adjusted(1, 1, -1, -1));
        editor_->show();
        editor_->raise();
        editor_->setFocus(Qt::OtherFocusReason);
        editor_->selectAll();
        update();
    }

    std::function<void(const QString &)> activated;

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        if (editor_->isVisible())
            editor_->setGeometry(rect().adjusted(1, 1, -1, -1));
        rebuild();
    }

    void changeEvent(QEvent *event) override
    {
        QWidget::changeEvent(event);
        if (event->type() == QEvent::FontChange) {
            applyFontMetrics();
            rebuild();
        }
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QColor background = theme_ ? theme_->bgElevated : palette().base().color();
        const QColor border = editor_->isVisible() && editor_->hasFocus() && theme_ ? theme_->accentPrimary
            : theme_ ? theme_->borderControl : palette().mid().color();
        const QColor text = theme_ ? theme_->textSecondary : palette().text().color();
        const QColor leafText = theme_ ? theme_->textPrimary : palette().windowText().color();
        const QColor hover = theme_ ? theme_->rowHover : palette().highlight().color();
        const QColor separator = theme_ ? theme_->textDimmed : palette().mid().color();

        painter.setPen(QPen(border, 1.0));
        painter.setBrush(background);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 4.0, 4.0);
        if (path_.isEmpty())
            return;

        QFont leafFont = font();
        leafFont.setWeight(QFont::DemiBold);
        for (int index = 0; index < segments_.size(); ++index) {
            const auto &segment = segments_.at(index);
            const bool isLeaf = index == segments_.size() - 1;
            if (!segment.ellipsis && index == hovered_) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(hover);
                painter.drawRoundedRect(QRectF(segment.rect).adjusted(0, 1, 0, -1), 2.0, 2.0);
            }
            painter.setFont(isLeaf && !segment.ellipsis ? leafFont : font());
            painter.setPen(segment.ellipsis ? separator : (isLeaf ? leafText : text));
            painter.drawText(segment.rect, Qt::AlignCenter, segment.text);
            if (!isLeaf) {
                const int separatorX = segment.rect.right() + separatorGap() / 2;
                painter.setFont(font());
                painter.setPen(separator);
                painter.drawText(QRect(separatorX, segment.rect.top(), separatorGap(), segment.rect.height()),
                                 Qt::AlignCenter, QStringLiteral("\u203A"));
            }
        }
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        const int hit = segmentAt(event->position().toPoint());
        if (hit != hovered_) {
            hovered_ = hit;
            update();
        }
        setCursor(hit >= 0 ? Qt::PointingHandCursor : Qt::IBeamCursor);
        QWidget::mouseMoveEvent(event);
    }

    void leaveEvent(QEvent *event) override
    {
        if (hovered_ >= 0) {
            hovered_ = -1;
            update();
        }
        QWidget::leaveEvent(event);
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() != Qt::LeftButton) {
            if (event->button() == Qt::RightButton)
                showPathMenu(event->position().toPoint());
            QWidget::mousePressEvent(event);
            return;
        }
        const int hit = segmentAt(event->position().toPoint());
        if (hit < 0) {
            beginEditing();
            event->accept();
            return;
        }
        const auto segment = segments_.at(hit);
        if (segment.ellipsis) {
            QMenu menu(this);
            const auto folded = folded_.mid(std::max(0, hit));
            for (const auto &[label, path] : folded)
                menu.addAction(label, this, [this, path] { if (activated) activated(path); });
            menu.exec(mapToGlobal(event->position().toPoint()));
        } else if (activated && segment.path != path_) {
            // Re-clicking the leaf folder should not rescan the listing.
            activated(segment.path);
        }
        event->accept();
    }

    void mouseDoubleClickEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && segmentAt(event->position().toPoint()) < 0)
            beginEditing();
        QWidget::mouseDoubleClickEvent(event);
    }

    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (object == editor_ && event->type() == QEvent::KeyPress) {
            auto *key = static_cast<QKeyEvent *>(event);
            if (key->key() == Qt::Key_Escape) {
                hideEditor();
                return true;
            }
        }
        return QWidget::eventFilter(object, event);
    }

private:
    void applyFontMetrics()
    {
        const QFontMetrics metrics(font());
        // Match the inline editor's own padding so the strip does not jump when
        // it swaps between the breadcrumb and the text field.
        setFixedHeight(metrics.height() + metrics::scaled(10, font()));
    }

    int separatorGap() const
    {
        return QFontMetrics(font()).horizontalAdvance(QStringLiteral("\u203A")) + metrics::scaled(8, font());
    }

    int hitPadding() const { return metrics::scaled(7, font()); }

    void hideEditor()
    {
        if (!editor_->isVisible())
            return;
        editor_->hide();
        editor_->clearFocus();
        update();
    }

    void showPathMenu(const QPoint &position)
    {
        QMenu menu(this);
        menu.addAction(tr("Edit Path"), this, [this] { beginEditing(); });
        menu.addAction(tr("Copy Path"), this, [this] { QApplication::clipboard()->setText(path_); });
        menu.exec(mapToGlobal(position));
    }

    int segmentAt(const QPoint &position) const
    {
        for (int index = 0; index < segments_.size(); ++index) {
            if (segments_.at(index).rect.contains(position))
                return index;
        }
        return -1;
    }

    void rebuild()
    {
        segments_.clear();
        folded_.clear();
        hovered_ = -1;
        if (path_.isEmpty() || width() <= 0)
            return;
        const QFontMetrics fm(font());
        const int padding = hitPadding();
        const int gap = separatorGap();
        const int inner = width() - metrics::scaled(10, font());
        const int ellipsisWidth = fm.horizontalAdvance(QStringLiteral("…")) + 2 * padding;
        if (inner <= 2 * padding)
            return;

        QStringList chain;
        for (QDir cursor(path_);;) {
            chain.prepend(cursor.absolutePath());
            if (!cursor.cdUp())
                break;
        }
        struct Part
        {
            QString label;
            QString path;
            QString text;
            int width;
        };
        QList<Part> parts;
        const int cap = qMax(fm.horizontalAdvance(QStringLiteral("mmmmm")), (width() - gap) / 2);
        for (const auto &entry : std::as_const(chain)) {
            auto label = QFileInfo(entry).fileName();
            if (label.isEmpty())
                label = QDir::toNativeSeparators(entry);
            const int available = qMax(ellipsisWidth - 2 * padding, cap - 2 * padding);
            const auto shown = fm.elidedText(label, Qt::ElideMiddle, available);
            parts.append({label, entry, shown, fm.horizontalAdvance(shown) + 2 * padding});
        }

        // The leaf anchors the trail. If even its elided form cannot fit, it
        // takes whatever width the strip has and every ancestor drops away.
        auto &leaf = parts.last();
        if (leaf.width > inner) {
            leaf.text = fm.elidedText(leaf.label, Qt::ElideMiddle,
                                     qMax(fm.horizontalAdvance(QStringLiteral("…")), inner - 2 * padding));
            leaf.width = fm.horizontalAdvance(leaf.text) + 2 * padding;
        }
        int first = parts.size() - 1;
        int used = leaf.width;
        for (int index = parts.size() - 2; index >= 0; --index) {
            // Hiding anything before this segment costs one ellipsis, so only
            // add an ancestor when the fold marker would still fit beside it.
            const int reserve = index > 0 ? ellipsisWidth + gap : 0;
            if (used + parts.at(index).width + gap + reserve > inner)
                break;
            used += parts.at(index).width + gap;
            first = index;
        }
        bool folded = first > 0;
        if (folded && used + ellipsisWidth + gap > inner) {
            // No room for the marker: show the leaf alone rather than clip it.
            first = parts.size() - 1;
            folded = false;
        }

        int x = metrics::scaled(5, font());
        if (folded) {
            const QRect rect(x, 1, ellipsisWidth, height() - 2);
            segments_.append({QStringLiteral("…"), {}, rect, true});
            for (int index = 0; index < first; ++index)
                folded_.append({parts.at(index).label, parts.at(index).path});
            x = rect.right() + 1 + gap;
        }
        for (int index = first; index < parts.size(); ++index) {
            const auto &part = parts.at(index);
            const QRect rect(x, 1, part.width, height() - 2);
            segments_.append({part.text, part.path, rect, false});
            x = rect.right() + 1 + gap;
        }
    }

    struct Segment
    {
        QString text;
        QString path;
        QRect rect;
        bool ellipsis = false;
    };

    std::optional<ThemeTokens> theme_;
    QString path_;
    QList<Segment> segments_;
    QList<QPair<QString, QString>> folded_;
    QLineEdit *editor_ = nullptr;
    int hovered_ = -1;
};

// The borderless frame has no decoration to separate it from a dark desktop,
// so a one-pixel theme outline is painted over the window edge. It stays
// transparent for the mouse and sits under the resize handles.
class FramelessOutline final : public QWidget
{
public:
    explicit FramelessOutline(QWidget *parent)
        : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setFocusPolicy(Qt::NoFocus);
    }

    void setColor(const QColor &color)
    {
        color_ = color;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        if (!color_.isValid())
            return;
        QPainter painter(this);
        painter.setPen(color_);
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(rect().adjusted(0, 0, -1, -1));
    }

private:
    QColor color_;
};

// A frameless window loses the window manager's resize grip on every edge. A
// ring of thin handles puts the native system resize back on all four sides
// and corners while still leaving the window free of platform chrome.
class ResizeHandle final : public QWidget
{
public:
    ResizeHandle(QWidget *window, Qt::Edges edges)
        : QWidget(window), window_(window), edges_(edges)
    {
        setAttribute(Qt::WA_NoSystemBackground);
        setAccessibleName(tr("Resize window"));
        if ((edges_ & Qt::LeftEdge && edges_ & Qt::TopEdge) || (edges_ & Qt::RightEdge && edges_ & Qt::BottomEdge))
            setCursor(Qt::SizeFDiagCursor);
        else if ((edges_ & Qt::RightEdge && edges_ & Qt::TopEdge) || (edges_ & Qt::LeftEdge && edges_ & Qt::BottomEdge))
            setCursor(Qt::SizeBDiagCursor);
        else if (edges_ & (Qt::LeftEdge | Qt::RightEdge))
            setCursor(Qt::SizeHorCursor);
        else
            setCursor(Qt::SizeVerCursor);
    }

protected:
    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton) {
            if (auto *handle = window_->windowHandle()) {
                handle->startSystemResize(edges_);
                event->accept();
                return;
            }
        }
        QWidget::mousePressEvent(event);
    }

private:
    QWidget *window_;
    Qt::Edges edges_;
};

class WindowResizeBorder final
{
public:
    explicit WindowResizeBorder(QWidget *window)
        : window_(window)
    {
        const std::array<Qt::Edges, 8> specs{
            Qt::LeftEdge, Qt::RightEdge, Qt::TopEdge, Qt::BottomEdge,
            Qt::LeftEdge | Qt::TopEdge, Qt::RightEdge | Qt::TopEdge,
            Qt::LeftEdge | Qt::BottomEdge, Qt::RightEdge | Qt::BottomEdge,
        };
        for (const auto edges : specs)
            handles_.append(new ResizeHandle(window_, edges));
    }

    void setActive(bool active)
    {
        active_ = active;
        updateGeometry();
    }

    void updateGeometry()
    {
        const bool shown = active_ && window_->isVisible() && !window_->isMaximized() && !window_->isFullScreen();
        for (auto *handle : std::as_const(handles_))
            handle->setVisible(shown);
        if (!shown)
            return;
        const int thickness = qMax(3, metrics::scaled(4, window_->font()));
        const int corner = thickness * 2;
        const int width = window_->width();
        const int height = window_->height();
        handles_.at(0)->setGeometry(0, 0, thickness, height);
        handles_.at(1)->setGeometry(width - thickness, 0, thickness, height);
        handles_.at(2)->setGeometry(0, 0, width, thickness);
        handles_.at(3)->setGeometry(0, height - thickness, width, thickness);
        handles_.at(4)->setGeometry(0, 0, corner, corner);
        handles_.at(5)->setGeometry(width - corner, 0, corner, corner);
        handles_.at(6)->setGeometry(0, height - corner, corner, corner);
        handles_.at(7)->setGeometry(width - corner, height - corner, corner, corner);
        // Edges first, then corners, so a corner keeps its diagonal cursor and
        // wins the hit test where the two overlap.
        for (int index = 0; index < handles_.size(); ++index) {
            if (index >= 4)
                handles_.at(index)->raise();
        }
    }

private:
    QWidget *window_;
    QList<ResizeHandle *> handles_;
    bool active_ = false;
};

namespace {

QColor iconContrastOn(const QColor &fill)
{
    // Icons sit on the fill the style sheet actually paints, which is the brand
    // colour deepened until its ink clears 4.5:1.
    return inkOn(legibleFill(fill));
}

QString facetLabelForClause(QStringView clause)
{
    for (const auto &[label, expression] : facetDefinitions) {
        if (clause == QLatin1StringView(expression))
            return QCoreApplication::translate("MainWindow", label);
    }
    return clause.toString();
}

} // namespace

MainWindow::MainWindow(const Profile &profile, Session session, Preferences preferences)
    : profile_(profile),
      session_(std::move(session)),
      preferences_(preferences),
      typography_(QApplication::font()),
      files_(new FileModel(this)),
      filtered_(new FileFilterModel(files_, this)),
      playback_(new Playback(this)),
      tray_(new QSystemTrayIcon(this)),
      trayPoll_(new QTimer(this)),
      indexWatcher_(new QFileSystemWatcher(this)),
      folderWatcher_(new QFileSystemWatcher(this)),
      folderWatchDebounce_(new QTimer(this)),
      indexChanges_(new QTimer(this)),
      indexReconcile_(new QTimer(this)),
      indexVolumePoll_(new QTimer(this))
{
    history_ = new QUndoStack(this);
    scanPool_.setMaxThreadCount(2);
    scanPool_.setThreadPriority(QThread::LowPriority);
    searchPool_.setMaxThreadCount(1);
    searchPool_.setThreadPriority(QThread::LowPriority);
    indexPool_.setMaxThreadCount(1);
    indexPool_.setThreadPriority(QThread::LowPriority);
    indexSearchPool_.setMaxThreadCount(2);
    exportPool_.setMaxThreadCount(1);
    exportPool_.setThreadPriority(QThread::LowPriority);
    peaksPool_.setMaxThreadCount(1);
    peaksPool_.setThreadPriority(QThread::LowPriority);
    detailPool_.setMaxThreadCount(1);
    detailPool_.setThreadPriority(QThread::LowPriority);
    throttleScans_->store(preferences_.throttleScans, std::memory_order_relaxed);
    setMidiSoundFontPath(preferences_.midiSoundFont);
    playback_->setOutputSettings(preferences_.audioOutput);
    playingPath_ = session_.playbackPath;
    position_ = session_.playbackPosition;
    // Fusion supplies the widget geometry; ControlStyle adds the theme-drawn
    // check box indicator on top of it.
    installControlStyle();
    applyTheme();
    buildUi();
    // The restored file has not been decoded yet; seed the lane count from the
    // previous run so the canvas opens at the remembered lane height instead of
    // a single default lane and then growing.
    if (waveform_)
        waveform_->setChannelCount(session_.waveformChannels);
    applyTheme();
    if (preferences_.borderlessWindow)
        setBorderlessWindow(true);
    applyMotion();
    if (auto *hints = QGuiApplication::styleHints()) {
        // A desktop that flips between light and dark while Somium runs should
        // not need a restart to be followed.
        connect(hints, &QStyleHints::colorSchemeChanged, this, [this] {
            if (preferences_.themeId == QStringLiteral("system"))
                applyTheme();
        });
    }
    connect(files_, &QAbstractItemModel::modelReset, this, [this] {
        searchMetadata_.cancel();
        searchMetadata_.setFuture({});
        if (openingFiles_)
            inspectFilterMetadata();
    });
    connect(&searchMetadata_, &QFutureWatcher<QList<SearchMetadata>>::finished, this, [this] {
        const auto future = searchMetadata_.future();
        if (future.isFinished() && !future.isCanceled() && future.resultCount() > 0) {
            filtered_->setSearchMetadata(future.result());
            updateMetadata();
            updateStatus();
        }
    });
    connect(&selectedMetadata_, &QFutureWatcher<QList<SearchMetadata>>::finished, this, [this] {
        const auto future = selectedMetadata_.future();
        if (!future.isFinished() || future.isCanceled() || future.resultCount() == 0)
            return;
        if (!globalMode_) {
            auto cached = files_->metadata();
            cached.resize(files_->rowCount());
            const auto updated = future.result();
            for (qsizetype index = 0; index < metadataRefreshFiles_.size() && index < updated.size(); ++index) {
                const auto row = files_->indexForPath(metadataRefreshFiles_.at(index).path);
                if (row.isValid())
                    cached[row.row()] = updated.at(index);
            }
            filtered_->setSearchMetadata(std::move(cached));
        }
        metadata_->inspect(nullptr, preferences_.tagEncoding, {});
        updateMetadata();
        if (!preferences_.indexRoots.isEmpty()) {
            for (const auto &file : metadataRefreshFiles_)
                forceIndexMetadata_.insert(file.path);
            indexChanges_->start();
        }
        statusBar()->showMessage(tr("Refreshed metadata for %n file(s).", nullptr, metadataRefreshFiles_.size()), 5000);
    });
    connect(&indexState_, &QFutureWatcher<IndexState>::finished, this, [this] {
        const auto future = indexState_.future();
        if (!future.isFinished() || future.isCanceled() || future.resultCount() == 0)
            return;
        indexUpdating_ = false;
        const auto state = future.result();
        if (state.volumesChanged) {
            forceIndexMetadata_.unite(state.forceMetadata);
            indexChanges_->start();
            return;
        }
        clearActivity(Activity::Index);
        currentIndexState_ = state;
        if (!state.error.isEmpty())
            showStatusError(tr("Search index unavailable. %1").arg(state.error));
        if (currentIndexState_.error.isEmpty()) {
            bool learnedVolume = false;
            for (auto entry = state.volumeLocations.cbegin(); entry != state.volumeLocations.cend(); ++entry) {
                if (preferences_.indexRoots.contains(entry.key())
                    && preferences_.indexVolumeLocations.value(entry.key()) != entry.value()) {
                    preferences_.indexVolumeLocations.insert(entry.key(), entry.value());
                    learnedVolume = true;
                }
            }
            if (learnedVolume && !profile_.savePreferences(preferences_))
                showStatusError(tr("Could not save the indexed volume identities."));
            watchIndexPaths();
            trace(QStringLiteral("index.updated"), currentIndexState_.files);
            if (!globalMode_)
                statusBar()->showMessage(tr("Search index updated · %1 files").arg(state.files), 4000);
        }
        if (globalMode_)
            requestIndexPage();
        if (indexDirty_) {
            indexDirty_ = false;
            rebuildIndex();
        }
    });
    connect(&indexResults_, &QFutureWatcher<IndexResult>::finished, this, &MainWindow::applyIndexPage);
    connect(&metadataWrite_, &QFutureWatcher<TagWriteResult>::finished, this, &MainWindow::finishMetadataWrite);
    connect(&userTagEdit_, &QFutureWatcher<QString>::finished, this, &MainWindow::finishUserTagEdit);
    connect(&trashFiles_, &QFutureWatcher<QStringList>::finished, this, [this] {
        if (openingFiles_) {
            auto remaining = files_->files();
            remaining.removeIf([](const AudioFile &file) { return !QFileInfo::exists(file.path); });
            files_->setFiles(std::move(remaining));
        } else {
            refresh();
        }
        if (!preferences_.indexRoots.isEmpty())
            indexChanges_->start();
        const auto failures = trashFiles_.result();
        if (!failures.isEmpty()) {
            auto *message = new QMessageBox(QMessageBox::Warning, tr("Move to Trash"),
                tr("Some files could not be moved to Trash."), QMessageBox::Ok, this);
            message->setDetailedText(failures.join(u'\n'));
            message->setAttribute(Qt::WA_DeleteOnClose);
            message->open();
        }
    });
    indexChanges_->setSingleShot(true);
    indexChanges_->setInterval(180);
    indexReconcile_->setInterval(60'000);
    // Mount discovery reads the mount table, never the mounted trees, so the
    // poll stays cheap; it only has to be fast enough to notice a remount while
    // the user is looking at an offline root.
    indexVolumePoll_->setInterval(5000);
    // One save or copy produces a burst of directory notifications, so the
    // browsed folder refreshes once the burst settles. A change made by another
    // application is news in Cache mode too, so this path rescans instead of
    // re-reading the snapshot the change has just invalidated.
    folderWatchDebounce_->setSingleShot(true);
    folderWatchDebounce_->setInterval(250);
    connect(folderWatcher_, &QFileSystemWatcher::directoryChanged, folderWatchDebounce_,
            qOverload<>(&QTimer::start));
    connect(folderWatchDebounce_, &QTimer::timeout, this, [this] {
        if (globalMode_ || scansPaused_ || openingFiles_)
            return;
        refreshFolder(false);
    });
    const auto scheduleIndexRefresh = [this] { indexChanges_->start(); };
    connect(indexWatcher_, &QFileSystemWatcher::directoryChanged, this, scheduleIndexRefresh);
    connect(indexWatcher_, &QFileSystemWatcher::fileChanged, this, scheduleIndexRefresh);
    connect(indexChanges_, &QTimer::timeout, this, &MainWindow::rebuildIndex);
    connect(indexReconcile_, &QTimer::timeout, this, &MainWindow::rebuildIndex);
    connect(indexVolumePoll_, &QTimer::timeout, this, [this] {
        if (!indexUpdating_ && !indexedVolumes_.isRunning())
            indexedVolumes_.setFuture(QtConcurrent::run(&indexPool_, &mountedLibraryVolumes));
    });
    connect(&indexedVolumes_, &QFutureWatcher<LibraryVolumes>::finished, this, [this] {
        if (!indexUpdating_ && indexVolumePoll_->isActive() && indexedVolumes_.result() != currentIndexState_.observedVolumes)
            indexChanges_->start();
    });
    connect(&metadataExport_, &QFutureWatcher<MetadataExport>::finished, this, [this] {
        const auto future = metadataExport_.future();
        if (!metadataExportPending_ || !future.isFinished())
            return;
        metadataExportPending_ = false;
        metadataExport_.setFuture({});
        clearActivity(Activity::MetadataExport);
        if (future.isCanceled() || future.resultCount() == 0)
            return;
        const auto result = future.result();
        if (!result.error.isEmpty()) {
            showStatusError(tr("Could not export metadata. %1").arg(result.error));
            return;
        }
        if (result.destination.isEmpty())
            QApplication::clipboard()->setText(result.text);
        const auto message = result.destination.isEmpty()
            ? tr("Copied %1 files × %2 fields as %3.") : tr("Exported %1 files × %2 fields as %3.");
        statusBar()->showMessage(message.arg(result.rows).arg(result.columns).arg(result.format), 5000);
    });
    connect(&clipExport_, &QFutureWatcher<ClipExport>::finished, this, [this] {
        const auto future = clipExport_.future();
        if (!clipExportPending_ || !future.isFinished())
            return;
        clipExportPending_ = false;
        clipExport_.setFuture({});
        clearActivity(Activity::ClipExport);
        auto dragFolder = std::exchange(clipDragFolder_, {});
        if (future.isCanceled() || future.resultCount() == 0) {
            if (dragFolder)
                statusBar()->clearMessage();
            return;
        }
        const auto result = future.result();
        if (!dragFolder && !openingFiles_ && std::any_of(result.paths.cbegin(), result.paths.cend(),
            [this](const QString &path) { return QFileInfo(path).absolutePath() == session_.directory; }))
            refresh();
        if (!result.error.isEmpty()) {
            const auto message = result.paths.isEmpty() ? tr("Could not export audio. %1")
                : tr("Exported %n clip(s) before an error. %1", nullptr, result.paths.size());
            showStatusError(message.arg(result.error));
        } else if (dragFolder) {
            statusBar()->clearMessage();
            if (waveform_->takeClipDrag(clipDragRequest_) && isVisible()
                && QApplication::mouseButtons().testFlag(Qt::LeftButton)) {
                auto *drag = new QDrag(waveform_);
                auto *data = new QMimeData;
                data->setUrls({QUrl::fromLocalFile(result.paths.constFirst())});
                drag->setMimeData(data);
                if (drag->exec(Qt::CopyAction) == Qt::CopyAction)
                    dragFolder->setAutoRemove(false);
            }
            return;
        } else if (result.paths.size() == 1) {
            statusBar()->showMessage(tr("Exported %1").arg(QDir::toNativeSeparators(result.paths.constFirst())), 6000);
        } else {
            const auto folder = QFileInfo(result.paths.constFirst()).absolutePath();
            statusBar()->showMessage(tr("Exported %n clip(s) to %1", nullptr, result.paths.size())
                                         .arg(QDir::toNativeSeparators(folder)), 6000);
        }
    });
    applyTypography();
    configureTray();
    files_->setFiles(std::move(session_.cachedRows));
    restoreSelection(session_.selectedPath);
    search_->setFocus();

    if (session_.geometry.isEmpty() || !restoreGeometry(session_.geometry))
        resize(1000, 640);
    // Dock areas, tabification, floating placement and the dock sizes live in
    // the main window's own state; the sidebar width lives in the splitter.
    if (!session_.layout.isEmpty())
        restoreState(session_.layout);
    if (browser_ && !session_.browserState.isEmpty())
        browser_->restoreState(session_.browserState);
    if (navigation_)
        navigation_->setVisible(preferences_.foldersSidebarVisible);

    connect(&scan_, &QFutureWatcher<DirectoryListing>::finished, this, &MainWindow::applyListing);
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
        persistSession();
        if (columnSave_->isActive())
            preferences_.fileColumns = globalMode_ ? folderColumns_ : table_->horizontalHeader()->saveState();
        if (volumeDirty_ || columnSave_->isActive())
            profile_.savePreferences(preferences_);
    });
    updateStatus();
    updateTransport();
    updateNavigationState();
}

MainWindow::~MainWindow()
{
    if (cancelMetadataWrite_)
        cancelMetadataWrite_->store(true);
    metadataWrite_.waitForFinished();
    userTagEdit_.waitForFinished();
    trashFiles_.waitForFinished();
    scan_.cancel();
    searchMetadata_.cancel();
    selectedMetadata_.cancel();
    indexState_.cancel();
    indexResults_.cancel();
    clipExport_.cancel();
    peaks_.cancel();
    detailPeaks_.cancel();
    snappedPoints_.cancel();
    markers_.cancel();
    playback_->disconnect(this);
    table_->viewport()->removeEventFilter(this);
    metadata_->disconnect(this);
    table_->selectionModel()->disconnect(this);
}

void MainWindow::buildUi()
{
    setWindowTitle(QApplication::applicationName());
    setWindowIcon(appIcon());
    auto *content = new QWidget(this);
    content->setProperty("surface", QStringLiteral("secondary"));
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    // The status strip stays visible while any tracked background task runs,
    // and only the recording task offers a stop action of its own.
    activity_ = new ActivityStatus(statusBar());
    statusBar()->addPermanentWidget(activity_);
    connect(activity_, &ActivityStatus::cancelRequested, this, [this] {
        if (activities_[int(Activity::Recording)].active && recording_)
            playback_->stopRecording();
    });
    buildTransport(layout, content);
    errorBanner_ = new ErrorBanner(content);
    connect(errorBanner_, &ErrorBanner::dismissed, this, &MainWindow::updateStatus);
    layout->addWidget(errorBanner_);

    // Search & filter command bar (surface="secondary")
    auto *searchContainer = new QWidget(content);
    searchContainer->setProperty("surface", QStringLiteral("secondary"));
    auto *searchOuter = new QVBoxLayout(searchContainer);
    // No left inset: the field is the head of the list it filters, so its frame
    // has to start on the same pixel column as the table's rows.
    searchOuter->setContentsMargins(0, 6, 8, 6);
    searchOuter->setSpacing(5);

    search_ = new SearchLineEdit(searchContainer);
    search_->setAccessibleName(tr("Filter files"));
    search_->setPlaceholderText(tr("Filter files  (e.g. desc:metal hz:>=96000 -snow)"));
    search_->setToolTip(tr("Name, ext, parent, path, desc, artist, orig, tag, has, lossless, hz, bits, ch, "
                           "dur, size, bpm, key.\nType a field name or press Ctrl+Space for the list; F1 "
                           "opens the full reference."));
    search_->setClearButtonEnabled(true);
    search_->installEventFilter(this);
    auto *searchBar = new QHBoxLayout;
    searchBar->setContentsMargins(0, 0, 0, 0);
    searchBar->setSpacing(4);
    searchBar->addWidget(search_, 1);

    // The vocabulary is what a first reader cannot guess, so it lives in a
    // menu that opens from the field itself instead of in a strip underneath.
    // A strip that appears on focus and leaves on the first keystroke moved
    // everything below it twice per query, and clicking its own button counted
    // as leaving the field - the row vanished from under the pointer.
    auto *fieldsButton = new QToolButton(searchContainer);
    fieldsButton->setText(tr("Fields"));
    fieldsButton->setPopupMode(QToolButton::InstantPopup);
    fieldsButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
    fieldsButton->setFocusPolicy(Qt::NoFocus);
    fieldsButton->setProperty("flatAction", true);
    fieldsButton->setToolTip(tr("Every field the filter understands; the reference opens at the end of the menu"));
    auto *fieldsMenu = new QMenu(fieldsButton);
    fieldsMenu->setToolTipsVisible(true);
    // Grouped by what a qualifier does: seventeen names in one run read as a
    // wall, three short runs read as a vocabulary.
    std::array<QMenu *, 3> kindMenus{};
    const auto addKind = [fieldsMenu, &kindMenus](SearchFieldInfo::Kind kind, const QString &label) {
        auto *submenu = fieldsMenu->addMenu(label);
        kindMenus[static_cast<int>(kind)] = submenu;
    };
    addKind(SearchFieldInfo::Kind::Text, tr("Text fields"));
    addKind(SearchFieldInfo::Kind::Presence, tr("Presence tests"));
    addKind(SearchFieldInfo::Kind::Number, tr("Number fields"));
    for (const auto &field : searchFields()) {
        auto *action = kindMenus[static_cast<int>(field.kind)]->addAction(field.prefix);
        action->setToolTip(field.summary);
        connect(action, &QAction::triggered, this, [this, prefix = field.prefix] { insertSearchSample(prefix); });
    }
    fieldsMenu->addSeparator();
    fieldsMenu->addAction(tr("Open the reference…"), this, [this] { showHelp(HelpDialog::Page::Search); });
    fieldsButton->setMenu(fieldsMenu);
    searchBar->addWidget(fieldsButton);

    dimMatches_ = new QPushButton(tr("Dim"), searchContainer);
    dimMatches_->setToolTip(tr("Dim nonmatching rows instead of hiding them"));
    dimMatches_->setCheckable(true);
    dimMatches_->setChecked(preferences_.dimNonmatches);
    filtered_->setDimmed(preferences_.dimNonmatches);
    globalSearch_ = new QPushButton(tr("Global"), searchContainer);
    globalSearch_->setToolTip(tr("Search across all indexed library folders"));
    globalSearch_->setCheckable(true);
    indexRoots_ = new QToolButton(searchContainer);
    indexRoots_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    clearSimilarity_ = new QPushButton(tr("Clear Similarity"), searchContainer);
    clearSimilarity_->hide();
    connect(clearSimilarity_, &QPushButton::clicked, this, [this] {
        similarSound_.clear();
        clearSimilarity_->hide();
        applySearchText();
    });
    indexRoots_->setText(tr("Index Folders"));
    indexRoots_->setToolTip(tr("Index folders — add or remove them from the folder tree"));
    indexRoots_->hide();
    facetButton_ = new QToolButton(searchContainer);
    facetButton_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    facetButton_->setText(tr("Facets"));
    previousPage_ = new QPushButton(tr("Prev"), searchContainer);
    nextPage_ = new QPushButton(tr("Next"), searchContainer);
    // Paging without a position is guesswork: name the visible range and the
    // total so a reader knows where the page sits in the library.
    pageStatus_ = new QLabel(searchContainer);
    pageStatus_->setProperty("role", QStringLiteral("secondary"));
    pageStatus_->setAlignment(Qt::AlignCenter);
    pageStatus_->setMinimumWidth(metrics::scaled(120, font()));
    previousPage_->hide();
    nextPage_->hide();
    pageStatus_->hide();
    // The filter field carries the stretch, so the row is anchored from the
    // right and anything after Global keeps a fixed distance from the margin.
    // The one command that swaps with the mode - "Dim" while filtering a
    // folder, "Index Folders" while Global searches the index - therefore has
    // to stand to Global's left; the field simply absorbs the difference in
    // width. Placing the index command after Global moved the button itself
    // and pulled Global over by its width, which read as the index button
    // pushing the whole cluster sideways.
    searchBar->addWidget(indexRoots_);
    for (auto *button : {dimMatches_, globalSearch_, previousPage_})
        searchBar->addWidget(button);
    searchBar->addWidget(pageStatus_);
    searchBar->addWidget(nextPage_);
    searchBar->addWidget(clearSimilarity_);
    searchBar->addWidget(facetButton_);
    searchOuter->addLayout(searchBar);

    facetChipsBar_ = new QWidget(searchContainer);
    facetChipsLayout_ = new QHBoxLayout(facetChipsBar_);
    facetChipsLayout_->setContentsMargins(0, 0, 0, 0);
    facetChipsLayout_->setSpacing(4);
    facetChipsBar_->hide();
    searchOuter->addWidget(facetChipsBar_);

    searchError_ = new QLabel(searchContainer);
    searchError_->setProperty("role", QStringLiteral("error"));
    searchError_->setWordWrap(true);
    searchError_->hide();
    searchOuter->addWidget(searchError_);

    // The filter belongs to the list it filters, not to the window: it moves
    // into the right pane so its left edge lines up with the table, and the
    // folder tree, which lives in the other pane, grows up into the row the bar
    // used to occupy across the full width.

    connect(dimMatches_, &QPushButton::toggled, this, [this](bool enabled) {
        preferences_.dimNonmatches = enabled;
        filtered_->setDimmed(enabled);
        profile_.savePreferences(preferences_);
        refreshIcons();
    });
    connect(globalSearch_, &QPushButton::toggled, this, [this](bool enabled) {
        setGlobalSearch(enabled);
        refreshIcons();
    });
    connect(indexRoots_, &QToolButton::clicked, this, [this] { showIndexRoots(QPoint(0, indexRoots_->height())); });
    connect(facetButton_, &QToolButton::clicked, this, &MainWindow::showFacets);
    connect(previousPage_, &QPushButton::clicked, this, [this] {
        indexOffset_ = qMax(0, indexOffset_ - indexPageSize);
        requestIndexPage();
    });
    connect(nextPage_, &QPushButton::clicked, this, [this] {
        indexOffset_ += indexPageSize;
        requestIndexPage();
    });

    auto *browser = new HairlineSplitter(Qt::Horizontal, content);
    browser_ = browser;
    browser->setObjectName(QStringLiteral("browserSplitter"));
    // A one-pixel handle is all the eye needs but far too small a target; the
    // sheet insets the painted background so the extra width stays invisible.
    browser->setHandleWidth(metrics::scaled(7, font()));
    browser->setChildrenCollapsible(false);

    // Left sidebar navigation (surface="secondary")
    auto *navigation = new QWidget(browser);
    navigation_ = navigation;
    navigation->setProperty("surface", QStringLiteral("secondary"));
    auto *navigationLayout = new QVBoxLayout(navigation);
    navigationLayout->setContentsMargins(0, 0, 0, 0);
    navigationLayout->setSpacing(0);

    auto *navHeader = new QWidget(navigation);
    navHeader->setProperty("surface", QStringLiteral("secondary"));
    auto *shortcuts = new QHBoxLayout(navHeader);
    shortcuts->setContentsMargins(6, 4, 6, 4);
    shortcuts->setSpacing(4);
    favorites_ = new QToolButton(navHeader);
    favorites_->setText(tr("Favorites"));
    favorites_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    favorites_->setProperty("flatAction", true);
    savedSearches_ = new QToolButton(navHeader);
    savedSearches_->setText(tr("Saved"));
    savedSearches_->setToolTip(tr("Saved Searches"));
    savedSearches_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    savedSearches_->setProperty("flatAction", true);
    shortcuts->addWidget(favorites_);
    shortcuts->addWidget(savedSearches_);
    shortcuts->addStretch();
    navigationLayout->addWidget(navHeader);
    navigationLayout->addWidget(makeDivider(Qt::Horizontal, navigation, true));

    connect(favorites_, &QToolButton::clicked, this, &MainWindow::showFavorites);
    connect(savedSearches_, &QToolButton::clicked, this, &MainWindow::showSavedSearches);
    folderModel_ = new FolderFileSystemModel(browser);
    folderModel_->setFilter(QDir::AllDirs | QDir::NoDotAndDotDot | QDir::Drives);
    folderTree_ = new FileDragView<QTreeView>(navigation, [this] {
        const auto path = folderModel_->filePath(folderTree_->currentIndex());
        return path.isEmpty() ? QStringList{} : QStringList{path};
    });
    navigationLayout->addWidget(folderTree_, 1);
    folderTree_->setAccessibleName(tr("Folders"));
    folderTree_->setModel(folderModel_);
    folderBadges_ = new FolderBadgeDelegate(&theme_.tokens, folderTree_);
    folderTree_->setItemDelegate(folderBadges_);
    updateFolderMarkers();
    folderTree_->setDragDropMode(QAbstractItemView::DragOnly);
    folderTree_->setHeaderHidden(true);
    folderTree_->setIndentation(16);
    folderTree_->setFrameShape(QFrame::NoFrame);
    for (int column = 1; column < folderModel_->columnCount(); ++column)
        folderTree_->hideColumn(column);
    connect(folderTree_, &QTreeView::clicked, this, [this](const QModelIndex &item) {
        const auto path = folderModel_->filePath(item);
        if (!path.isEmpty() && path != session_.directory)
            switchDirectory(path);
    });
    connect(folderModel_, &QFileSystemModel::directoryLoaded, this, &MainWindow::restoreFolderTree);
    // A path resolves one level at a time, so each level can finish only after
    // its rows arrive. Coalesce the retries: a loading directory inserts rows
    // in bursts and a walk per row would be quadratic.
    connect(folderModel_, &QFileSystemModel::rowsInserted, this,
            [this](const QModelIndex &parent) {
                if (folderTreeRevealPending_)
                    scheduleFolderTreeReveal();
                if (!folderTreePathLoading_ || parent != folderTreeWaitParent_ || folderTreeRetryPending_)
                    return;
                folderTreeRetryPending_ = true;
                QTimer::singleShot(50, this, [this] {
                    folderTreeRetryPending_ = false;
                    restoreFolderTree();
                });
            }, Qt::QueuedConnection);
    folderTree_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(folderTree_, &QTreeView::customContextMenuRequested, this, [this](const QPoint &point) {
        const auto index = folderTree_->indexAt(point);
        const auto path = folderModel_->filePath(index);
        if (path.isEmpty())
            return;
        QMenu menu(folderTree_);
        menu.addAction(tr("Open Folder"), this, [this, path] { switchDirectory(path); });
        menu.addSeparator();
        // Index and favorite membership are edited here, on the folder itself,
        // so both the tree badges and the menus stay in step with one action.
        const bool indexed = isFolderIn(preferences_.indexRoots, path);
        menu.addAction(indexed ? tr("Remove from Index") : tr("Add to Index"), this,
                       [this, path, indexed] { setFolderIndexed(path, !indexed); });
        const bool saved = isFolderIn(preferences_.favoriteFolders, path);
        menu.addAction(saved ? tr("Remove from Favorites") : tr("Add to Favorites"), this,
                       [this, path, saved] { setFolderFavorite(path, !saved); });
        menu.exec(folderTree_->viewport()->mapToGlobal(point));
    });

    // Center workspace container: compact folder path strip + virtual file table
    auto *tablePane = new QWidget(browser);
    tablePane->setProperty("surface", QStringLiteral("primary"));
    auto *tablePaneLayout = new QVBoxLayout(tablePane);
    tablePaneLayout->setContentsMargins(0, 0, 0, 0);
    tablePaneLayout->setSpacing(0);
    // The filter travels with the table; the divider under it is the same
    // hairline the shell used to draw between the bar and the workspace.
    tablePaneLayout->addWidget(searchContainer);
    tablePaneLayout->addWidget(makeDivider(Qt::Horizontal, tablePane));

    auto *dirStrip = new QWidget(tablePane);
    dirStrip->setProperty("surface", QStringLiteral("secondary"));
    auto *directoryBar = new QHBoxLayout(dirStrip);
    directoryBar->setContentsMargins(8, 4, 8, 4);
    directoryBar->setSpacing(6);
    browseButton_ = new QPushButton(tr("Browse…"), dirStrip);
    browseButton_->setToolTip(tr("Browse Folder…"));
    recursive_ = new QCheckBox(tr("Subfolders"), dirStrip);
    recursive_->setToolTip(tr("Include subfolders"));
    recursive_->setChecked(session_.recursive);
    // The sidebar collapses to nothing, so its own header cannot be the way
    // back; this toggle stays on the table side where it is always reachable.
    // It belongs to the strip's glyph row, so it stays an icon: a text label
    // stood taller than the crumbs beside it and owned more width than the
    // control deserves.
    sidebarToggle_ = new QToolButton(dirStrip);
    sidebarToggle_->setProperty("sidebarToggle", true);
    sidebarToggle_->setToolButtonStyle(Qt::ToolButtonIconOnly);
    sidebarToggle_->setAccessibleName(tr("Folders Sidebar"));
    sidebarToggle_->setCheckable(true);
    sidebarToggle_->setChecked(preferences_.foldersSidebarVisible);
    sidebarToggle_->setToolTip(preferences_.foldersSidebarVisible
        ? tr("Hide the folder sidebar  (Ctrl+B)")
        : tr("Show the folder sidebar  (Ctrl+B)"));
    connect(sidebarToggle_, &QToolButton::clicked, this, &MainWindow::setFolderSidebarVisible);

    // The path strip keeps the whole visit history reachable: back and forward
    // step through it, up walks one level, and the breadcrumb itself jumps to
    // any ancestor (or folds the ones that no longer fit behind an ellipsis).
    const auto navButton = [dirStrip] {
        auto *button = new QToolButton(dirStrip);
        button->setProperty("flatAction", true);
        button->setAutoRaise(true);
        return button;
    };
    backButton_ = navButton();
    backButton_->setToolTip(tr("Back  (Alt+Shift+Left)"));
    backButton_->setAccessibleName(tr("Back"));
    forwardButton_ = navButton();
    forwardButton_->setToolTip(tr("Forward  (Alt+Shift+Right)"));
    forwardButton_->setAccessibleName(tr("Forward"));
    upButton_ = navButton();
    upButton_->setToolTip(tr("Up one level  (Alt+Shift+Up)"));
    upButton_->setAccessibleName(tr("Up One Level"));
    recentButton_ = navButton();
    recentButton_->setToolTip(tr("Recently opened folders"));
    recentButton_->setAccessibleName(tr("Recent Folders"));
    breadcrumb_ = new BreadcrumbBar(dirStrip);
    // The editor inside the breadcrumb is the folder field: typing a path in
    // place of the crumb keeps the old behaviour, and the crumb returns after
    // Enter or Escape.
    directory_ = breadcrumb_->editor();
    directory_->setAccessibleName(tr("Folder path"));
    directory_->setText(session_.directory);
    breadcrumb_->setPath(session_.directory);
    breadcrumb_->activated = [this](const QString &text) {
        if (!text.isEmpty())
            switchDirectory(QDir(session_.directory).absoluteFilePath(text));
    };
    directoryHistory_ = session_.directory.isEmpty() ? QStringList{} : QStringList{session_.directory};
    directoryHistoryIndex_ = directoryHistory_.isEmpty() ? -1 : 0;

    directoryBar->addWidget(sidebarToggle_);
    directoryBar->addWidget(backButton_);
    directoryBar->addWidget(forwardButton_);
    directoryBar->addWidget(upButton_);
    directoryBar->addWidget(breadcrumb_, 1);
    directoryBar->addWidget(recentButton_);
    directoryBar->addWidget(browseButton_);
    directoryBar->addWidget(recursive_);
    connect(backButton_, &QToolButton::clicked, this, &MainWindow::navigateBack);
    connect(forwardButton_, &QToolButton::clicked, this, &MainWindow::navigateForward);
    connect(upButton_, &QToolButton::clicked, this, &MainWindow::navigateUp);
    connect(recentButton_, &QToolButton::clicked, this, [this] {
        showRecentFolders();
    });
    tablePaneLayout->addWidget(dirStrip);
    tablePaneLayout->addWidget(makeDivider(Qt::Horizontal, tablePane));

    // The table and its empty notice share one slot. The notice carries the
    // next action, because a new profile opens on a home folder that may hold
    // no audio at all, and a blank pane cannot say whether that is the folder
    // or the scan.
    const auto chooseFolder = [this] {
        const auto path = QFileDialog::getExistingDirectory(this, tr("Browse Folder"), session_.directory);
        if (!path.isEmpty())
            switchDirectory(path);
    };
    libraryPages_ = new QStackedWidget(tablePane);
    table_ = new FileDragView<QTableView>(libraryPages_, [this] {
        QStringList paths;
        for (const auto &file : selectedFiles()) {
            if (!file.offline)
                paths.append(file.path);
        }
        return paths;
    });
    table_->setFrameShape(QFrame::NoFrame);
    libraryPages_->addWidget(table_);
    auto *empty = new EmptyStatePage(libraryPages_, QStringLiteral("primary"));
    libraryEmpty_ = empty;
    emptyTitle_ = empty->title;
    emptyBody_ = empty->body;
    emptyOpen_ = new QPushButton(tr("Open Folder…"), empty);
    emptyOpen_->setToolTip(tr("Browse for a folder of audio files"));
    emptyHome_ = new QPushButton(tr("Home Folder"), empty);
    emptyAddIndex_ = new QPushButton(tr("Add Index Folder…"), empty);
    emptyAddIndex_->setToolTip(tr("Index a folder so Global search can find it"));
    emptyRecursive_ = new QPushButton(tr("Include Subfolders"), empty);
    emptyClearFilter_ = new QPushButton(tr("Clear Filter"), empty);
    emptyShowFolder_ = new QPushButton(tr("Back to Folder View"), empty);
    emptyRefresh_ = new QPushButton(tr("Refresh"), empty);
    for (auto *button : {emptyOpen_, emptyHome_, emptyAddIndex_, emptyRecursive_,
                         emptyClearFilter_, emptyShowFolder_, emptyRefresh_})
        empty->actions->addWidget(button);
    libraryPages_->addWidget(libraryEmpty_);
    libraryPages_->setCurrentWidget(table_);
    tablePaneLayout->addWidget(libraryPages_, 1);

    connect(emptyOpen_, &QPushButton::clicked, this, chooseFolder);
    connect(emptyHome_, &QPushButton::clicked, this, [this] { switchDirectory(QDir::homePath()); });
    connect(emptyAddIndex_, &QPushButton::clicked, this, [this] {
        const auto start = session_.directory.isEmpty() ? QDir::homePath() : session_.directory;
        const auto path = QFileDialog::getExistingDirectory(this, tr("Add Index Folder"), start);
        if (!path.isEmpty())
            setFolderIndexed(path, true);
    });
    connect(emptyRecursive_, &QPushButton::clicked, this, [this] { recursive_->setChecked(true); });
    connect(emptyClearFilter_, &QPushButton::clicked, this, [this] {
        activeFacets_.clear();
        similarSound_.clear();
        clearSimilarity_->hide();
        if (search_->text().isEmpty())
            applySearchText();
        else
            search_->clear();
    });
    connect(emptyShowFolder_, &QPushButton::clicked, this, [this] { globalSearch_->setChecked(false); });
    connect(emptyRefresh_, &QPushButton::clicked, this, [this] {
        if (globalMode_)
            rebuildIndex();
        else
            refresh();
    });

    auto *choose = browseButton_;
    table_->setModel(filtered_);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    table_->setDragDropMode(QAbstractItemView::DragDrop);
    table_->setDropIndicatorShown(false);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    table_->setAlternatingRowColors(false);
    table_->setShowGrid(false);
    table_->setMouseTracking(true);
    table_->viewport()->setMouseTracking(true);
    tableDelegate_ = new TextDelegate(typography_,
        {FileModel::Size, FileModel::Modified, FileModel::Duration, FileModel::SampleRate, FileModel::Channels},
        table_, &theme_.tokens);
    table_->setItemDelegate(tableDelegate_);
    table_->viewport()->installEventFilter(this);
    table_->installEventFilter(this);
    connect(table_, &QTableView::clicked, this, [this] {
        if (mouseAuditions_ && !preferences_.doubleClickAuditions)
            playSelection(false);
    });
    connect(table_, &QTableView::doubleClicked, this, [this] {
        if (mouseAuditions_)
            playSelection(true);
    });
    connect(table_, &QTableView::activated, this, [this] {
        if (QApplication::keyboardModifiers() == Qt::NoModifier && !mouseAuditions_)
            playSelection(false);
    });
    table_->verticalHeader()->hide();
    auto *columns = table_->horizontalHeader();
    columns->setSectionResizeMode(QHeaderView::Interactive);
    columns->setSectionsMovable(true);
    columns->setSortIndicator(-1, Qt::AscendingOrder);
    table_->setColumnWidth(FileModel::Name, 230);
    table_->setColumnWidth(FileModel::Parent, 145);
    table_->setColumnWidth(FileModel::Size, 80);
    table_->setColumnWidth(FileModel::Modified, 130);
    table_->setColumnWidth(FileModel::Path, 335);
    table_->setColumnWidth(FileModel::Duration, 90);
    table_->setColumnWidth(FileModel::SampleRate, 120);
    table_->setColumnWidth(FileModel::Description, 280);
    table_->setColumnWidth(FileModel::Title, 140);
    table_->setColumnWidth(FileModel::Artist, 110);
    for (int column = FileModel::Extension; column < FileModel::ColumnCount; ++column)
        table_->setColumnHidden(column, true);
    const std::array defaultColumns{FileModel::Name, FileModel::Size, FileModel::Duration,
                                    FileModel::Title, FileModel::Artist, FileModel::Modified};
    for (int column : defaultColumns)
        table_->setColumnHidden(column, false);
    for (int position = 0; position < int(defaultColumns.size()); ++position)
        columns->moveSection(columns->visualIndex(defaultColumns[position]), position);
    table_->setSortingEnabled(true);
    if (!preferences_.fileColumns.isEmpty()) {
        columns->restoreState(preferences_.fileColumns);
        table_->setColumnHidden(FileModel::Name, false);
    }
    columns->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(columns, &QHeaderView::customContextMenuRequested, this, &MainWindow::showColumnMenu);
    columnSave_ = new QTimer(this);
    columnSave_->setSingleShot(true);
    columnSave_->setInterval(250);
    const auto saveColumns = [this] { columnSave_->start(); };
    connect(columns, &QHeaderView::sectionMoved, this, saveColumns);
    connect(columns, &QHeaderView::sectionResized, this, saveColumns);
    connect(columns, &QHeaderView::sortIndicatorChanged, this, saveColumns);
    connect(columnSave_, &QTimer::timeout, this, [this, columns] {
        preferences_.fileColumns = globalMode_ ? folderColumns_ : columns->saveState();
        profile_.savePreferences(preferences_);
    });
    table_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(table_, &QTableView::customContextMenuRequested, this, &MainWindow::showFileMenu);
    auto *copyCell = new QAction(tr("Copy This Cell Value"), table_);
    copyCell->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    table_->addAction(copyCell);
    bindShortcut(QStringLiteral("copy_cell"), copyCell, {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C)});
    connect(copyCell, &QAction::triggered, this, [this] {
        const auto item = table_->currentIndex();
        if (item.isValid())
            QApplication::clipboard()->setText(item.data().toString());
    });
    auto *copyBatch = new QAction(tr("Batch Copy Metadata"), table_);
    copyBatch->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    table_->addAction(copyBatch);
    bindShortcut(QStringLiteral("copy_metadata"), copyBatch, {QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_C)});
    connect(copyBatch, &QAction::triggered, this, [this] {
        const auto &presets = preferences_.metadataExportPresets;
        const auto preset = std::find_if(presets.cbegin(), presets.cend(), [this](const MetadataExportPreset &value) {
            return value.name == preferences_.metadataCopyPreset;
        });
        if (preset != presets.cend())
            startPresetMetadataExport(selectedFiles(), *preset, false);
        else
            startMetadataExport(selectedFiles(), preferences_.metadataCopyFormat, MetadataScope::VisibleColumns, false);
    });
    const auto addFileShortcut = [this](const QString &id, const QString &name, const QKeySequence &key, const auto &operation) {
        auto *action = new QAction(name, table_);
        action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        action->setAutoRepeat(false);
        table_->addAction(action);
        bindShortcut(id, action, key.isEmpty() ? QList<QKeySequence>{} : QList<QKeySequence>{key});
        connect(action, &QAction::triggered, this, operation);
        return action;
    };
    addFileShortcut(QStringLiteral("cut_files"), tr("Cut Files"), QKeySequence::Cut, [this] { setFileClipboard(true); });
    addFileShortcut(QStringLiteral("copy_files"), tr("Copy Files"), QKeySequence::Copy, [this] { setFileClipboard(false); });
    addFileShortcut(QStringLiteral("paste_files"), tr("Paste Files"), QKeySequence::Paste, [this] { pasteFiles(); });
    addFileShortcut(QStringLiteral("rename"), tr("Rename File"), QKeySequence(Qt::Key_F2), [this] { renameSelectedFile(); });
    addFileShortcut(QStringLiteral("trash"), tr("Move to Trash"), QKeySequence(Qt::Key_Delete), [this] { trashSelectedFiles(); });
    addFileShortcut(QStringLiteral("locate_file"), tr("Show in File Manager"), {}, [this] {
        if (const auto path = selectedPath(); !path.isEmpty() && !table_->currentIndex().data(FileModel::offlineRole).toBool())
            showInFileManager(path, this);
    });
    addFileShortcut(QStringLiteral("edit_tags"), tr("Edit User Tags"), QKeySequence(Qt::CTRL | Qt::Key_T), [this] {
        QStringList paths;
        for (const auto &file : selectedFiles())
            paths.append(file.path);
        if (!paths.isEmpty())
            editUserTags(paths);
    });
    addFileShortcut(QStringLiteral("edit_metadata"), tr("Edit Embedded Metadata"),
                    QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_M), [this] {
        QStringList paths;
        for (const auto &file : selectedFiles()) {
            if (!file.offline)
                paths.append(file.path);
        }
        if (!paths.isEmpty())
            editEmbeddedMetadata(paths);
    });
    // The command never hides: a reader who has never set up the index still
    // has to be able to find it, and the setup is one confirmation away.
    similarAction_ = addFileShortcut(QStringLiteral("find_similar"), tr("Find Similar Sounds"),
                                     QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S), [this] {
        if (const auto path = selectedPath(); !path.isEmpty())
            ensureSimilarityReady(path);
    });
    similarAction_->setToolTip(tr("Searches the index for sounds whose acoustic features are close to the "
                                  "selected file"));
    browser->insertWidget(0, navigation);
    browser->addWidget(tablePane);
    browser->setStretchFactor(1, 1);
    browser->setSizes({216, 784});
    layout->addWidget(browser, 1);
    setCentralWidget(content);

    batch_ = new BatchDock(profile_, preferences_, history_, this);
    addDockWidget(Qt::LeftDockWidgetArea, batch_);
    batch_->hide();
    connect(batch_, &BatchDock::outputsChanged, this, [this](const QStringList &paths) {
        if (!openingFiles_ && paths.contains(session_.directory))
            refresh();
    });
    metadata_ = new MetadataDock(typography_, profile_.userTagDatabase(), this);
    addDockWidget(Qt::RightDockWidgetArea, metadata_);
    metadata_->hide();
    connect(metadata_, &QDockWidget::visibilityChanged, this, &MainWindow::updateMetadata);
    connect(metadata_, &MetadataDock::editRequested, this, [this](const QString &path) {
        editEmbeddedMetadata({path});
    });
    connect(metadata_, &MetadataDock::searchRequested, this, [this](const QString &filter) {
        QString error;
        const auto text = Query::appendFilter(search_->text(), filter, error);
        if (text.isEmpty()) {
            statusBar()->showMessage(error, 4000);
            return;
        }
        search_->setText(text);
        search_->setFocus(Qt::ShortcutFocusReason);
        search_->end(false);
    });
    connect(metadata_, &MetadataDock::statusMessage, this, [this](const QString &message) {
        statusBar()->showMessage(message, 2000);
    });
    connect(table_->selectionModel(), &QItemSelectionModel::currentChanged, this, &MainWindow::updateMetadata);

    // The themed sheet hides the platform title buttons, which leaves a dock
    // with no way to close or float itself. Each dock therefore carries its own
    // header drawn in the application's language.
    dockTitles_ = {new DockTitleBar(batch_), new DockTitleBar(metadata_)};
    batch_->setTitleBarWidget(dockTitles_.at(0));
    metadata_->setTitleBarWidget(dockTitles_.at(1));
    for (auto *title : dockTitles_)
        title->applyTheme(theme_.tokens);

    connect(search_, &QLineEdit::textChanged, this, &MainWindow::applySearchText);
    // The list is the catalogue the reference prints, so the popup cannot offer
    // a qualifier the parser would reject.
    QStringList qualifiers;
    for (const auto &field : searchFields())
        qualifiers.append(field.prefix);
    completion_ = new QCompleter(qualifiers, search_);
    completion_->setWidget(search_);
    completion_->setCaseSensitivity(Qt::CaseInsensitive);
    connect(search_, &QLineEdit::textEdited, this, [this](const QString &text) {
        const auto position = search_->cursorPosition();
        const auto start = completionStart(text, position);
        const auto token = QStringView(text).sliced(start, position - start);
        // The popup used to wait for a typed colon, which asked the reader to
        // know the field name before the field name could be offered. A bare
        // prefix opens it instead, so "hz" offers "hz:" as it is typed. Once
        // the colon is in, the qualifier is complete and the list closes.
        if (token.size() < 2 || token.endsWith(u':')) {
            completion_->popup()->hide();
            return;
        }
        completion_->setCompletionPrefix(token.toString());
        if (completion_->completionCount() == 0) {
            completion_->popup()->hide();
            return;
        }
        completion_->complete();
    });
    connect(completion_, qOverload<const QString &>(&QCompleter::activated), this, [this](const QString &field) {
        auto text = search_->text();
        const auto position = search_->cursorPosition();
        const auto start = completionStart(text, position);
        text.replace(start, position - start, field);
        search_->setText(text);
        search_->setCursorPosition(static_cast<int>(start + field.size()));
    });
    // The breadcrumb owns the folder editor; its returnPressed handler routes
    // the typed text through the same resolution, so the window does not bind
    // the field twice and scan the folder twice.
    connect(choose, &QPushButton::clicked, this, chooseFolder);
    connect(recursive_, &QCheckBox::toggled, this, [this](bool checked) {
        session_.recursive = checked;
        if (preferences_.folderScanMode == FolderScanMode::Cache) {
            if (globalMode_)
                savedFolder_ = {};
            else if (!openingFiles_)
                files_->setFiles({});
        }
        browseFolder();
    });

    auto *fileMenu = menuBar()->addMenu(tr("&File"));
    auto *browse = fileMenu->addAction(tr("Browse Folder…"), choose, &QPushButton::click);
    bindShortcut(QStringLiteral("browse_folder"), browse, {QKeySequence::Open});
    fileMenu->addAction(tr("Paste Files into This Folder"), this, &MainWindow::pasteFiles);
    auto *reload = fileMenu->addAction(tr("Refresh"), this, [this] {
        if (globalMode_)
            rebuildIndex();
        else
            refresh();
    });
    bindShortcut(QStringLiteral("refresh"), reload, refreshDefaultKeys());
    auto *reloadTags = fileMenu->addAction(tr("Refresh Selected Metadata"), this, &MainWindow::refreshSelectedMetadata);
    bindShortcut(QStringLiteral("refresh_metadata"), reloadTags, {QKeySequence(Qt::SHIFT | Qt::Key_F5)});
    auto *rescan = fileMenu->addAction(tr("Rescan Folder and Metadata"), this, [this] {
        if (globalMode_)
            globalSearch_->setChecked(false);
        rescanFolderMetadata_ = true;
        refresh();
    });
    bindShortcut(QStringLiteral("rescan"), rescan, {QKeySequence(Qt::CTRL | Qt::Key_F5)});
    auto *preferences = fileMenu->addAction(tr("Preferences…"), this, [this] { showPreferences(); });
    auto preferenceKeys = QKeySequence::keyBindings(QKeySequence::Preferences);
    if (preferenceKeys.isEmpty())
        preferenceKeys.append(QKeySequence(Qt::CTRL | Qt::Key_Comma));
    bindShortcut(QStringLiteral("preferences"), preferences, preferenceKeys);
    auto *recoverMetadata = fileMenu->addAction(tr("Retry Metadata Recovery"), this, &MainWindow::recoverEmbeddedMetadata);
    connect(fileMenu, &QMenu::aboutToShow, this, [this, recoverMetadata] {
        recoverMetadata->setVisible(QFileInfo::exists(profile_.metadataJournal()));
        recoverMetadata->setEnabled(!metadataWrite_.isRunning() && !metadataWriteProgress_);
    });
    fileMenu->addSeparator();
    auto *quit = fileMenu->addAction(tr("Quit Completely"), qApp, &QCoreApplication::quit);
    bindShortcut(QStringLiteral("quit"), quit, {QKeySequence(Qt::CTRL | Qt::Key_Q)});

    auto *editMenu = menuBar()->addMenu(tr("&Edit"));
    undoAction_ = editMenu->addAction(tr("Undo"), this, [this] { history_->undo(); });
    bindShortcut(QStringLiteral("undo_slice"), undoAction_, {QKeySequence::Undo});
    redoAction_ = editMenu->addAction(tr("Redo"), this, [this] { history_->redo(); });
    auto redoKeys = QKeySequence::keyBindings(QKeySequence::Redo);
    if (redoKeys.isEmpty())
        redoKeys.append(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z));
    bindShortcut(QStringLiteral("redo"), redoAction_, redoKeys);
    const auto syncHistoryActions = [this] {
        const bool canUndo = history_->canUndo();
        const bool canRedo = history_->canRedo();
        undoAction_->setEnabled(canUndo);
        redoAction_->setEnabled(canRedo);
        undoAction_->setText(canUndo ? tr("Undo %1").arg(history_->undoText()) : tr("Undo"));
        redoAction_->setText(canRedo ? tr("Redo %1").arg(history_->redoText()) : tr("Redo"));
    };
    connect(history_, &QUndoStack::indexChanged, this, syncHistoryActions);
    connect(history_, &QUndoStack::undoTextChanged, this, syncHistoryActions);
    connect(history_, &QUndoStack::redoTextChanged, this, syncHistoryActions);
    syncHistoryActions();

    auto *viewMenu = menuBar()->addMenu(tr("&View"));
    viewMenu->setToolTipsVisible(true);
    // Directory travel lives at the top of View, where the path strip's own
    // buttons point. Alt+Left/Right already step through waveform markers, so
    // the history keys keep Shift to stay out of their way.
    backAction_ = viewMenu->addAction(tr("Back"), this, &MainWindow::navigateBack);
    bindShortcut(QStringLiteral("directory_back"), backAction_,
                 {QKeySequence(Qt::ALT | Qt::SHIFT | Qt::Key_Left)});
    forwardAction_ = viewMenu->addAction(tr("Forward"), this, &MainWindow::navigateForward);
    bindShortcut(QStringLiteral("directory_forward"), forwardAction_,
                 {QKeySequence(Qt::ALT | Qt::SHIFT | Qt::Key_Right)});
    upAction_ = viewMenu->addAction(tr("Up One Level"), this, &MainWindow::navigateUp);
    bindShortcut(QStringLiteral("directory_up"), upAction_,
                 {QKeySequence(Qt::ALT | Qt::SHIFT | Qt::Key_Up)});
    auto *editPath = viewMenu->addAction(tr("Edit Folder Path"), this, [this] {
        if (breadcrumb_)
            breadcrumb_->beginEditing();
    });
    bindShortcut(QStringLiteral("edit_folder_path"), editPath, {QKeySequence(Qt::CTRL | Qt::Key_L)});
    viewMenu->addAction(tr("Recent Folders"), this, &MainWindow::showRecentFolders);
    viewMenu->addSeparator();
    auto *themeMenu = viewMenu->addMenu(tr("Theme"));
    connect(themeMenu, &QMenu::aboutToShow, this, [this, themeMenu] { showThemeMenu(*themeMenu); });
    auto *borderless = viewMenu->addAction(tr("Borderless Window"));
    borderless->setCheckable(true);
    borderless->setChecked(preferences_.borderlessWindow);
    borderlessAction_ = borderless;
    connect(borderless, &QAction::toggled, this, [this](bool enabled) {
        setBorderlessWindow(enabled);
        preferences_.borderlessWindow = enabled;
        if (!profile_.savePreferences(preferences_))
            showStatusError(tr("Could not save the window appearance."));
    });
    auto *split = viewMenu->addAction(tr("Separate Waveform Channels"));
    split->setCheckable(true);
    split->setChecked(preferences_.separateWaveformChannels);
    splitChannelsAction_ = split;
    connect(split, &QAction::toggled, this, [this](bool enabled) {
        preferences_.separateWaveformChannels = enabled;
        waveform_->setSeparateChannels(enabled);
        profile_.savePreferences(preferences_);
    });
    foldersSidebarAction_ = viewMenu->addAction(tr("Folders Sidebar"));
    foldersSidebarAction_->setCheckable(true);
    foldersSidebarAction_->setChecked(preferences_.foldersSidebarVisible);
    bindShortcut(QStringLiteral("folders_sidebar"), foldersSidebarAction_,
        {QKeySequence(Qt::CTRL | Qt::Key_B)});
    connect(foldersSidebarAction_, &QAction::toggled, this, &MainWindow::setFolderSidebarVisible);
    // The header strip gets a break between what the window looks like and what
    // the table shows; a single fourteen-item run was read as one undivided
    // wall of check marks.
    viewMenu->addSeparator();
    auto *filter = viewMenu->addAction(tr("Filter Files"), this, [this] {
        globalSearch_->setChecked(false);
        search_->setFocus();
    });
    bindShortcut(QStringLiteral("filter"), filter, {QKeySequence::Find});
    auto *global = viewMenu->addAction(tr("Search Indexed Folders"), this, [this] {
        globalSearch_->setChecked(true);
        search_->setFocus();
    });
    bindShortcut(QStringLiteral("indexed_search"), global,
        {QKeySequence(Qt::CTRL | Qt::Key_K), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F)});
    auto *dim = viewMenu->addAction(tr("Toggle Dim Nonmatches"), dimMatches_, &QPushButton::click);
    bindShortcut(QStringLiteral("dim_nonmatches"), dim);
    // The chord and the row command already exist, but both live where a
    // reader who has never used the feature will not look; the menu entry is
    // the same action, shown where searches are launched.
    viewMenu->addAction(similarAction_);
    connect(viewMenu, &QMenu::aboutToShow, this, [this] {
        // A table command shown on the menu bar follows the table's selection,
        // so the entry cannot promise a file it does not have.
        similarAction_->setEnabled(!selectedPath().isEmpty());
    });
    viewMenu->addSeparator();
    auto *showMetadata = new QAction(tr("Metadata"), this);
    showMetadata->setCheckable(true);
    addAction(showMetadata);
    viewMenu->addAction(showMetadata);
    bindShortcut(QStringLiteral("metadata"), showMetadata, {QKeySequence(Qt::Key_F4)});
    connect(showMetadata, &QAction::triggered, metadata_, &QDockWidget::setVisible);
    connect(metadata_, &QDockWidget::visibilityChanged, showMetadata, &QAction::setChecked);
    viewMenu->addAction(batch_->toggleViewAction());
    viewMenu->addSeparator();
    auto *previousMarker = viewMenu->addAction(tr("Previous Marker"), this, [this] { waveform_->jumpToMarker(false); });
    bindShortcut(QStringLiteral("previous_marker"), previousMarker, {QKeySequence(Qt::ALT | Qt::Key_Left)});
    auto *nextMarker = viewMenu->addAction(tr("Next Marker"), this, [this] { waveform_->jumpToMarker(true); });
    bindShortcut(QStringLiteral("next_marker"), nextMarker, {QKeySequence(Qt::ALT | Qt::Key_Right)});
    auto *resetZoom = viewMenu->addAction(tr("Reset Waveform Zoom"), waveform_, &WaveformView::resetZoom);
    bindShortcut(QStringLiteral("reset_zoom"), resetZoom, {QKeySequence(Qt::CTRL | Qt::Key_0)});
    viewMenu->addSeparator();
    auto *resident = viewMenu->addAction(tr("Keep running in tray"));
    resident->setCheckable(true);
    resident->setChecked(preferences_.keepInTray);
    trayAction_ = resident;
    connect(resident, &QAction::toggled, this, [this](bool checked) {
        preferences_.keepInTray = checked;
        syncTray();
        if (!profile_.savePreferences(preferences_))
            showStatusError(tr("Could not save preferences."));
    });
    auto *escapeHides = viewMenu->addAction(tr("Escape hides window"));
    escapeHides->setCheckable(true);
    escapeHides->setChecked(preferences_.escapeHides);
    escapeHidesAction_ = escapeHides;
    connect(escapeHides, &QAction::toggled, this, [this](bool checked) {
        preferences_.escapeHides = checked;
        if (!profile_.savePreferences(preferences_))
            showStatusError(tr("Could not save preferences."));
    });

    scanModeButton_ = new QToolButton(statusBar());
    auto *scanMode = scanModeButton_;
    scanMode->setProperty("flatAction", true);
    scanMode->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    scanMode->setAccessibleName(tr("Folder Scan Mode"));
    scanMode->setToolTip(tr("Folder Scan Mode"));
    scanMode->setPopupMode(QToolButton::InstantPopup);
    auto *scanMenu = new QMenu(scanMode);
    auto *scanModes = new QActionGroup(scanMenu);
    for (const auto &[mode, label] : {std::pair{FolderScanMode::Detail, tr("Detail")},
            std::pair{FolderScanMode::Cache, tr("Cache")}, std::pair{FolderScanMode::Bullet, tr("Bullet")}}) {
        auto *action = scanModes->addAction(label);
        scanMenu->addAction(action);
        action->setCheckable(true);
        action->setData(static_cast<int>(mode));
        // The three names are the whole visible difference between modes; the
        // sentence that says what each one reads rides with the item, because
        // the status bar has room for one word and no more.
        action->setToolTip(scanModeSummary(mode));
        if (mode == preferences_.folderScanMode) {
            action->setChecked(true);
            scanMode->setText(label);
        }
        connect(action, &QAction::triggered, this, [this, scanMode, mode, label] {
            if (mode == preferences_.folderScanMode)
                return;
            preferences_.folderScanMode = mode;
            scanMode->setText(label);
            updateScanModeTooltip();
            refreshIcons();
            const bool saved = profile_.savePreferences(preferences_);
            if (!openingFiles_) {
                if (!globalMode_)
                    filtered_->setSearchMetadata({});
                else
                    savedFolder_.metadata.clear();
                browseFolder();
            }
            if (!saved)
                showStatusError(tr("Could not save preferences."));
        });
    }
    scanMenu->setToolTipsVisible(true);
    scanMenu->addSeparator();
    auto *pauseScans = scanMenu->addAction(tr("Pause Background Scans"));
    pauseScans->setCheckable(true);
    connect(pauseScans, &QAction::toggled, this, [this](bool paused) {
        scansPaused_ = paused;
        scan_.setSuspended(paused);
        searchMetadata_.setSuspended(paused);
        indexState_.setSuspended(paused);
        if (paused)
            clearActivity(Activity::Index);
        else if (indexUpdating_ && !preferences_.indexRoots.isEmpty())
            setActivity(Activity::Index, preferences_.indexAcoustics
                ? tr("Updating search index · analyzing audio…") : tr("Updating search index…"), -1);
        updateStatus();
    });
    auto *throttleScans = scanMenu->addAction(tr("Throttle Background Scans"));
    throttleScans->setCheckable(true);
    throttleScans->setChecked(preferences_.throttleScans);
    throttleScansAction_ = throttleScans;
    connect(throttleScans, &QAction::toggled, this, [this](bool enabled) {
        preferences_.throttleScans = enabled;
        throttleScans_->store(enabled, std::memory_order_relaxed);
        if (!profile_.savePreferences(preferences_))
            showStatusError(tr("Could not save preferences."));
    });
    scanMenu->addSeparator();
    scanMenu->addAction(tr("Folder Scan Settings…"), this,
        [this] { showPreferences(PreferencesPage::Workspace); });
    scanMenu->addAction(tr("What the modes mean…"), this, [this] {
        showHelp(HelpDialog::Page::Browsing);
    });
    scanMode->setMenu(scanMenu);
    scanModeMenu_ = scanMenu;
    statusBar()->addPermanentWidget(scanMode);
    updateScanModeTooltip();
    auto *escape = new QAction(tr("Hide to Tray"), this);
    addAction(escape);
    bindShortcut(QStringLiteral("hide_to_tray"), escape, {QKeySequence(Qt::Key_Escape)});
    connect(escape, &QAction::triggered, this, [this] {
        if (preferences_.escapeHides && tray_->isVisible() && QSystemTrayIcon::isSystemTrayAvailable())
            hideToTray();
    });

    if (profile_.usesSystemPaths()) {
        auto *autostart = viewMenu->addAction(tr("Start with system in tray"));
        autostart->setCheckable(true);
        connect(viewMenu, &QMenu::aboutToShow, this, [autostart] {
            const QSignalBlocker blocked(autostart);
            autostart->setChecked(autostartEnabled());
        });
        connect(autostart, &QAction::toggled, this, [this, autostart](bool enabled) {
            if (!setAutostartEnabled(enabled)) {
                const QSignalBlocker blocked(autostart);
                autostart->setChecked(autostartEnabled());
                showStatusError(tr("Could not update startup settings."));
            }
        });
    }

    viewMenu->addSeparator();
    auto *interfaceSettings = viewMenu->addAction(tr("Interface Settings…"), this,
        [this] { showPreferences(PreferencesPage::Workspace); });
    bindShortcut(QStringLiteral("interface_settings"), interfaceSettings);

    auto *playMenu = menuBar()->addMenu(tr("&Playback"));
    auto *playAction = new QAction(tr("Play or Pause"), this);
    // Transport keys stay available while a transport control has focus. Text
    // editors accept the shortcut override themselves, so Space still types in
    // the search and metadata fields.
    playAction->setShortcutContext(Qt::WindowShortcut);
    playAction->setAutoRepeat(false);
    table_->addAction(playAction);
    playMenu->addAction(playAction);
    bindShortcut(QStringLiteral("play_pause"), playAction, {QKeySequence(Qt::Key_Space)});
    connect(playAction, &QAction::triggered, this, &MainWindow::togglePlayback);
    playPauseAction_ = playAction;
    auto *stopAction = playMenu->addAction(tr("Stop Playback"), this, &MainWindow::stopPlayback);
    bindShortcut(QStringLiteral("stop_playback"), stopAction);
    auto *doubleClick = playMenu->addAction(tr("Double-click to Audition"));
    doubleClick->setCheckable(true);
    doubleClick->setChecked(preferences_.doubleClickAuditions);
    doubleClickAction_ = doubleClick;
    connect(doubleClick, &QAction::toggled, this, [this](bool enabled) {
        preferences_.doubleClickAuditions = enabled;
        profile_.savePreferences(preferences_);
    });
    auto *retainPosition = playMenu->addAction(tr("Keep Position when Switching Files"));
    retainPosition->setCheckable(true);
    retainPosition->setChecked(preferences_.keepPlaybackPosition);
    keepPositionAction_ = retainPosition;
    connect(retainPosition, &QAction::toggled, this, [this](bool enabled) {
        preferences_.keepPlaybackPosition = enabled;
        profile_.savePreferences(preferences_);
    });
    auto *modeMenu = playMenu->addMenu(tr("After Track Ends"));
    auto *modeGroup = new QActionGroup(this);
    const auto modeOption = [this, modeMenu, modeGroup](const QString &label, PlaybackMode mode) {
        auto *action = modeMenu->addAction(label);
        modeGroup->addAction(action);
        action->setCheckable(true);
        action->setChecked(preferences_.playbackMode == mode);
        action->setData(static_cast<int>(mode));
        playbackModeActions_.append(action);
        connect(action, &QAction::triggered, this, [this, mode] {
            preferences_.playbackMode = mode;
            profile_.savePreferences(preferences_);
        });
    };
    modeOption(tr("Stop"), PlaybackMode::PlayOne);
    modeOption(tr("Play Next"), PlaybackMode::Sequential);
    modeOption(tr("Repeat List"), PlaybackMode::RepeatList);
    modeOption(tr("Shuffle"), PlaybackMode::Shuffle);
    playMenu->addSeparator();
    auto *playbackSettings = playMenu->addAction(tr("Playback Settings…"), this,
        [this] { showPreferences(PreferencesPage::Playback); });
    bindShortcut(QStringLiteral("playback_settings"), playbackSettings);

    auto *selectionMenu = menuBar()->addMenu(tr("&Selection"));
    auto *restoreRange = selectionMenu->addAction(tr("Restore Previous Selection"), waveform_, &WaveformView::restoreSelection);
    bindShortcut(QStringLiteral("restore_selection"), restoreRange);
    auto *clearRange = selectionMenu->addAction(tr("Clear Selection"), waveform_, &WaveformView::clearSelection);
    bindShortcut(QStringLiteral("clear_selection"), clearRange);
    auto *removeSlice = selectionMenu->addAction(tr("Remove Slice at Playhead"), waveform_, &WaveformView::removeSliceNearPlayhead);
    bindShortcut(QStringLiteral("remove_slice"), removeSlice);
    auto *clearSlices = selectionMenu->addAction(tr("Clear Temporary Slices"), this, [this] {
        const auto count = waveform_->sliceRanges().size();
        if (count < 2)
            return;
        QMessageBox box(this);
        box.setIcon(QMessageBox::Question);
        box.setWindowTitle(tr("Clear Temporary Slices"));
        box.setText(tr("Clear all %n temporary slice(s)? You can undo this with Edit → Undo.", nullptr, count));
        auto *clear = box.addButton(tr("Clear Slices"), QMessageBox::DestructiveRole);
        box.addButton(QMessageBox::Cancel);
        box.exec();
        if (box.clickedButton() == clear)
            waveform_->clearSlices();
    });
    auto *mapping = selectionMenu->addAction(tr("Instant Mapping…"), this, &MainWindow::openTriggerMapping);
    bindShortcut(QStringLiteral("instant_mapping"), mapping);
    auto *playOnce = selectionMenu->addAction(tr("Play Selection Once"), this, &MainWindow::playSelectionOnce);
    bindShortcut(QStringLiteral("play_selection_once"), playOnce, {QKeySequence(Qt::SHIFT | Qt::Key_Space)});
    selectionMenu->addSeparator();
    auto *loopRange = selectionMenu->addAction(tr("Loop Selection"), this, [this] {
        const auto range = waveform_->selection();
        if (!range.valid() || playingPath_.isEmpty())
            return;
        loopStart_ = range.first;
        loopEnd_ = range.end;
        applyLoopRegion();
        if (!activePlayback_)
            audition(playingPath_, false);
        else if (pausedPlayback_)
            togglePlayback();
    });
    bindShortcut(QStringLiteral("loop_selection"), loopRange, {QKeySequence(Qt::SHIFT | Qt::Key_L)});
    auto *loopStart = selectionMenu->addAction(tr("Set Loop Start (A)"), this, &MainWindow::setLoopStartHere);
    bindShortcut(QStringLiteral("loop_start"), loopStart, {QKeySequence(Qt::Key_A)});
    auto *loopEnd = selectionMenu->addAction(tr("Set Loop End (B)"), this, &MainWindow::setLoopEndHere);
    bindShortcut(QStringLiteral("loop_end"), loopEnd, {QKeySequence(Qt::Key_B)});
    auto *clearLoop = selectionMenu->addAction(tr("Clear Loop Region"), this, &MainWindow::clearLoopRegion);
    bindShortcut(QStringLiteral("clear_loop"), clearLoop);
    selectionMenu->addSeparator();
    auto *crop = selectionMenu->addAction(tr("Quick Crop"), this, [this] { startClipExport(false, false); });
    bindShortcut(QStringLiteral("quick_crop"), crop, {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_E)});
    auto *cropTo = selectionMenu->addAction(tr("Quick Crop to Folder…"), this, [this] { startClipExport(false, true); });
    bindShortcut(QStringLiteral("quick_crop_to"), cropTo);
    auto *exportSlices = selectionMenu->addAction(tr("Export All Slices"), this, [this] { startClipExport(true, false); });
    bindShortcut(QStringLiteral("export_slices"), exportSlices);
    auto *snapMenu = selectionMenu->addMenu(tr("Snap to"));
    auto *snapGroup = new QActionGroup(this);
    const auto addSnap = [this, snapMenu, snapGroup](const QString &label, WaveformSnap mode) {
        auto *action = snapMenu->addAction(label);
        snapGroup->addAction(action);
        action->setCheckable(true);
        action->setChecked(preferences_.waveformSnap == mode);
        action->setData(static_cast<int>(mode));
        snapActions_.append(action);
        connect(action, &QAction::triggered, this, [this, mode] {
            preferences_.waveformSnap = mode;
            waveform_->setSnap(mode);
            snappedPoints_.cancel();
            profile_.savePreferences(preferences_);
        });
    };
    addSnap(tr("Off"), WaveformSnap::Off);
    addSnap(tr("Zero Crossing"), WaveformSnap::ZeroCrossing);
    addSnap(tr("Transient"), WaveformSnap::Transient);
    selectionMenu->addSeparator();
    // The canvas is where every undocumented gesture happens, so the gesture
    // reference is offered from the menu that owns the same operations.
    auto *gestures = selectionMenu->addAction(tr("Waveform Gestures…"), this,
        [this] { showHelp(HelpDialog::Page::Gestures); });
    gestures->setToolTip(tr("Every mouse and key gesture the canvas accepts, including the ones with no "
                            "button on screen"));
    selectionMenu->addSeparator();
    selectionMenu->addAction(tr("WAV Export Preset…"), this, [this] {
        const auto preset = editClipPreset(this, preferences_.clipPreset);
        if (preset && *preset != preferences_.clipPreset) {
            preferences_.clipPreset = *preset;
            if (!profile_.savePreferences(preferences_))
                showStatusError(tr("Could not save preferences."));
        }
    });
    selectionMenu->addSeparator();
    selectionMenu->addAction(tr("Selection Settings…"), this,
        [this] { showPreferences(PreferencesPage::Workspace); });
    auto *helpMenu = menuBar()->addMenu(tr("&Help"));
    auto *reference = helpMenu->addAction(tr("Gestures and Legend"), this,
        [this] { showHelp(HelpDialog::Page::Gestures); });
    // F1 rather than the platform's HelpContents binding: the reference is
    // promised as F1 in the help text and in the search field's tooltip, and a
    // theme that maps HelpContents elsewhere would break that promise. The
    // chord is there for keyboards or input methods that claim F1 first, which
    // is common on desktops with a system-level help grab.
    reference->setShortcuts({QKeySequence(Qt::Key_F1),
                             QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Slash)});
    reference->setShortcutContext(Qt::WindowShortcut);
    reference->setToolTip(tr("What the canvas, the table and the name-column marks mean"));
    auto *keys = helpMenu->addAction(tr("Keyboard Shortcuts…"), this,
        [this] { showHelp(HelpDialog::Page::Shortcuts); });
    // Ctrl+/ is the cheat-sheet chord most editors use, and unlike anything on
    // F1 it survives the desktops and input methods that grab the help key;
    // Ctrl+F1 stays as the conventional second choice.
    keys->setShortcuts({QKeySequence(Qt::CTRL | Qt::Key_Slash), QKeySequence(Qt::CTRL | Qt::Key_F1)});
    keys->setShortcutContext(Qt::WindowShortcut);
    keys->setToolTip(tr("Every command and the keys it answers to now; rebind them in Preferences → Shortcuts"));
    helpMenu->addAction(tr("Search Syntax…"), this, [this] { showHelp(HelpDialog::Page::Search); });
    helpMenu->addAction(tr("What the Marks Mean…"), this, [this] { showHelp(HelpDialog::Page::Marks); });
    helpMenu->addSeparator();
    helpMenu->addAction(tr("Diagnostics…"), this, [this] { showDiagnostics(); });
    helpMenu->addSeparator();
    helpMenu->addAction(tr("About Somium"), this, [this] { showAbout(); });
    connect(selectionMenu, &QMenu::aboutToShow, this, [=, this] {
        const bool hasRange = waveform_->selection().valid();
        const bool hasSlices = !waveform_->sliceRanges().isEmpty();
        restoreRange->setEnabled(waveform_->canRestoreSelection());
        clearRange->setEnabled(hasRange);
        removeSlice->setEnabled(hasSlices);
        loopRange->setEnabled(hasRange);
        loopStart->setEnabled(duration_ > 0);
        loopEnd->setEnabled(duration_ > 0);
        playOnce->setEnabled(hasRange && !playingPath_.isEmpty());
        clearSlices->setEnabled(hasSlices);
        crop->setEnabled(hasRange && !clipExportPending_);
        cropTo->setEnabled(crop->isEnabled());
        exportSlices->setEnabled(hasSlices && !clipExportPending_);
    });
}

void MainWindow::buildTransport(QVBoxLayout *layout, QWidget *content)
{
    // Zone 1: Consolidated Instrument Header Bar (surface="elevated")
    auto *headerBar = new QWidget(content);
    headerBar->setProperty("surface", QStringLiteral("elevated"));
    auto *heading = new QHBoxLayout(headerBar);
    heading->setContentsMargins(10, 6, 10, 6);
    heading->setSpacing(10);

    track_ = new QLabel(headerBar);
    track_->setTextFormat(Qt::PlainText);
    track_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    track_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    track_->setContextMenuPolicy(Qt::ActionsContextMenu);
    auto *copyPath = new QAction(tr("Copy Full Path"), track_);
    track_->addAction(copyPath);
    connect(copyPath, &QAction::triggered, this, [this] {
        if (!playingPath_.isEmpty())
            QApplication::clipboard()->setText(playingPath_);
    });

    format_ = new QLabel(headerBar);
    format_->setProperty("role", QStringLiteral("secondary"));
    format_->setTextFormat(Qt::PlainText);
    format_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    format_->setContextMenuPolicy(Qt::ActionsContextMenu);
    auto *copySummary = new QAction(tr("Copy Technical Summary"), format_);
    format_->addAction(copySummary);
    connect(copySummary, &QAction::triggered, this, [this] {
        if (!playingPath_.isEmpty())
            startMetadataExport({{playingPath_, -1, 0}}, MetadataFormat::Summary, MetadataScope::FullFile, false);
    });
    format_->setText(tr("—"));

    timecode_ = new QLabel(headerBar);
    timecode_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    visualizationPicker_ = new QComboBox(headerBar);
    auto *visualizationPicker = visualizationPicker_;
    visualizationPicker->setAccessibleName(tr("Visualization"));
    visualizationPicker->addItem(tr("Waveform"), int(Visualization::Waveform));
    visualizationPicker->addItem(tr("Spectrum"), int(Visualization::FrequencySpectrum));
    visualizationPicker->addItem(tr("Musical Spectrum"), int(Visualization::MusicalSpectrum));
    visualizationPicker->setCurrentIndex(visualizationPicker->findData(int(preferences_.visualization)));

    heading->addWidget(track_, 1);
    heading->addWidget(format_);
    heading->addWidget(makeDivider(Qt::Vertical, headerBar, true));
    heading->addWidget(timecode_);
    heading->addWidget(visualizationPicker);
    layout->addWidget(headerBar);
    layout->addWidget(makeDivider(Qt::Horizontal, content));

    // Zone 2: Visualization Canvas (surface="canvas")
    canvasStrip_ = new QWidget(content);
    canvasStrip_->setProperty("surface", QStringLiteral("canvas"));
    auto *visualizationRow = new QHBoxLayout(canvasStrip_);
    visualizationRow->setContentsMargins(0, 0, 0, 0);
    visualizationRow->setSpacing(0);

    visualization_ = new QStackedWidget(canvasStrip_);
    visualization_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    waveform_ = new WaveformView(visualization_);
    spectrum_ = new SpectrumView(visualization_);
    // With no file loaded the canvas used to be an empty lane that looked like
    // a failed decode; one sentence names the reason and survives a switch
    // between waveform and spectrum.
    canvasEmpty_ = new QWidget(visualization_);
    canvasEmpty_->setProperty("surface", QStringLiteral("canvas"));
    auto *canvasEmptyLayout = new QVBoxLayout(canvasEmpty_);
    canvasEmptyLayout->setContentsMargins(16, 8, 16, 8);
    canvasEmptyLabel_ = new QLabel(canvasEmpty_);
    canvasEmptyLabel_->setProperty("role", QStringLiteral("muted"));
    canvasEmptyLabel_->setAlignment(Qt::AlignCenter);
    canvasEmptyLabel_->setWordWrap(true);
    canvasEmptyLayout->addWidget(canvasEmptyLabel_);
    waveform_->setSeparateChannels(preferences_.separateWaveformChannels);
    waveform_->setLaneHeight(preferences_.waveformLaneHeight);
    waveform_->setSnap(preferences_.waveformSnap);
    connect(waveform_, &WaveformView::preferredHeightChanged, this, &MainWindow::applyCanvasHeight);
    connect(waveform_, &WaveformView::slicesChanged, this, [this] {
        const auto ranges = waveform_->sliceRanges();
        if (resettingTimeline_ || applyingSliceHistory_) {
            sliceBaseline_ = ranges;
            return;
        }
        if (ranges == sliceBaseline_)
            return;
        const auto previous = sliceBaseline_;
        sliceBaseline_ = ranges;
        sliceCommandsInHistory_ = true;
        history_->push(new CallbackCommand(tr("Slice Edit"),
            [this, previous] { applySliceHistory(previous); },
            [this, ranges] { applySliceHistory(ranges); }));
    });
    connect(waveform_, &WaveformView::clipDragRequested, this, [this](quint64 request, FrameRange) {
        startClipExport(false, false, request);
    });
    connect(waveform_, &WaveformView::clipDragCanceled, this, [this](quint64 request) {
        if (clipDragFolder_ && clipDragRequest_ == request)
            clipExport_.cancel();
    });
    connect(waveform_, &WaveformView::snapRequested, this, [this](quint64 revision, const QList<qint64> &points,
                                                               WaveformSnap mode) {
        if (playingPath_.isEmpty())
            return;
        snappedPoints_.cancel();
        snapRevision_ = revision;
        snapOriginal_ = points;
        snappedPoints_.setFuture(QtConcurrent::run(&detailPool_, &snapWaveformPoints, playingPath_, points, mode));
    });
    connect(&snappedPoints_, &QFutureWatcher<QList<qint64>>::finished, this, [this] {
        const auto future = snappedPoints_.future();
        if (future.isFinished() && !future.isCanceled() && future.resultCount() > 0)
            waveform_->applySnappedPoints(snapRevision_, snapOriginal_, future.result());
    });
    visualization_->addWidget(waveform_);
    visualization_->addWidget(spectrum_);
    visualization_->addWidget(canvasEmpty_);
    const auto applyVisualization = [this] {
        const auto mode = preferences_.visualization;
        spectrum_->setMusical(mode == Visualization::MusicalSpectrum);
        visualization_->setCurrentWidget(mode == Visualization::Waveform
            ? static_cast<QWidget *>(waveform_) : static_cast<QWidget *>(spectrum_));
        updateSpectrumCapture();
        updateCanvasPlaceholder();
    };
    applyVisualization();
    connect(visualizationPicker, &QComboBox::activated, this, [this, visualizationPicker, applyVisualization](int index) {
        preferences_.visualization = static_cast<Visualization>(visualizationPicker->itemData(index).toInt());
        applyVisualization();
        profile_.savePreferences(preferences_);
    });
    visualizationRow->addWidget(visualization_, 1);
    channelMeter_ = new ChannelMeter(canvasStrip_);
    channelMeter_->setChannels(2);
    connect(channelMeter_, &ChannelMeter::clipStateChanged, this, &MainWindow::setClippedState);
    connect(channelMeter_, &ChannelMeter::resetRequested, this, [this] { setClippedState(false); });
    visualizationRow->addWidget(channelMeter_);
    layout->addWidget(canvasStrip_);

    auto *grip = new CanvasGrip(content);
    grip->dragged = [this](int delta) {
        if (!canvasStrip_ || !waveform_)
            return;
        const int limit = canvasHeightLimit();
        const int height = qBound(waveform_->minimumCanvasHeight(), canvasStrip_->height() + delta, limit);
        canvasStrip_->setFixedHeight(height);
        const int lanes = qMax(1, waveform_->laneCount());
        // The overview rail is carved out of the canvas while zoomed, so the
        // lane preference has to discount it or a zoomed canvas would come
        // back shorter than the height the user dragged to.
        preferences_.waveformLaneHeight =
            qBound(WaveformView::minLaneHeight,
                   qRound(qreal(height - waveform_->rulerHeight() - waveform_->navigatorHeight()) / lanes),
                   WaveformView::maxLaneHeight);
    };
    grip->released = [this] {
        if (!waveform_)
            return;
        waveform_->setLaneHeight(preferences_.waveformLaneHeight);
        applyCanvasHeight();
        profile_.savePreferences(preferences_);
    };
    grip->resetRequested = [this] {
        preferences_.waveformLaneHeight = WaveformView::defaultLaneHeight;
        if (waveform_)
            waveform_->setLaneHeight(preferences_.waveformLaneHeight);
        applyCanvasHeight();
        profile_.savePreferences(preferences_);
    };
    layout->addWidget(grip);
    layout->addWidget(makeDivider(Qt::Horizontal, content));
    applyCanvasHeight();

    detailTimer_ = new QTimer(this);
    detailTimer_->setSingleShot(true);
    detailTimer_->setInterval(35);
    connect(waveform_, &WaveformView::viewChanged, this, &MainWindow::scheduleWaveformDetail);
    connect(detailTimer_, &QTimer::timeout, this, [this] {
        const auto range = waveform_->detailRange();
        if (range.valid() && waveform_->isVisible() && !playingPath_.isEmpty())
            detailPeaks_.setFuture(QtConcurrent::run(&detailPool_, &extractDetailPeaks, playingPath_, range));
    });
    connect(&detailPeaks_, &QFutureWatcher<WaveformPeaks>::finished, this, [this] {
        const auto future = detailPeaks_.future();
        if (future.isFinished() && !future.isCanceled() && future.resultCount() > 0)
            waveform_->setDetailPeaks(future.result());
    });
    connect(waveform_, &WaveformView::seekRequested, this, [this](qint64 position) {
        position_ = position;
        if (activePlayback_) {
            ++pendingSeeks_;
            playback_->seek(position);
        }
        updateTransport();
    });

    // Zone 3: Transport Control Strip (surface="elevated")
    auto *transportBar = new QWidget(content);
    transportBar->setProperty("surface", QStringLiteral("elevated"));
    auto *controls = new QHBoxLayout(transportBar);
    controls->setContentsMargins(8, 5, 8, 5);
    controls->setSpacing(4);

    previousTrack_ = new QPushButton(transportBar);
    previousTrack_->setToolTip(tr("Previous track in the current list"));
    previousTrack_->setAccessibleName(tr("Previous Track"));
    playPause_ = new QPushButton(tr("Play"), transportBar);
    playPause_->setProperty("accentRole", QStringLiteral("audio"));
    stopButton_ = new QPushButton(transportBar);
    stopButton_->setToolTip(tr("Stop"));
    stopButton_->setAccessibleName(tr("Stop"));
    nextTrack_ = new QPushButton(transportBar);
    nextTrack_->setToolTip(tr("Next track in the current list"));
    nextTrack_->setAccessibleName(tr("Next Track"));
    loopButton_ = new QToolButton(transportBar);
    loopButton_->setText(tr("Loop"));
    loopButton_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    loopButton_->setCheckable(true);
    loopButton_->setProperty("accentRole", QStringLiteral("audio"));
    loopButton_->setChecked(preferences_.loopPlayback);
    playback_->setLoop(preferences_.loopPlayback);

    pointAButton_ = new QPushButton(tr("A"), transportBar);
    pointAButton_->setToolTip(tr("Set loop start (A) · Drag the A chip in the waveform to move it"));
    pointAButton_->setAccessibleName(tr("Set A"));
    pointAButton_->setCheckable(true);
    pointAButton_->setProperty("accentRole", QStringLiteral("audio"));
    pointBButton_ = new QPushButton(tr("B"), transportBar);
    pointBButton_->setToolTip(tr("Set loop end (B) · Drag the B chip in the waveform to move it"));
    pointBButton_->setAccessibleName(tr("Set B"));
    pointBButton_->setCheckable(true);
    pointBButton_->setProperty("accentRole", QStringLiteral("audio"));
    clearRegionButton_ = new QToolButton(transportBar);
    clearRegionButton_->setToolTip(tr("Clear loop region"));
    clearRegionButton_->setAccessibleName(tr("Clear Loop Region"));
    playback_->setGain(preferences_.volumeDb);

    clipBadge_ = new QPushButton(tr("CLIP"), transportBar);
    clipBadge_->setProperty("clipBadge", true);
    clipBadge_->setProperty("clipped", false);
    // The width is pinned in pinClipBadgeWidth() once the numeric font is
    // applied: wide enough for the warning glyph, the label and the heavier
    // weight of the clipped state at whatever size the reader chose.
    clipBadge_->setIconSize(QSize(metrics::scaled(11, font()), metrics::scaled(11, font())));
    clipBadge_->setCursor(Qt::PointingHandCursor);
    clipBadge_->setAccessibleName(tr("Clip meter"));
    clipBadge_->setToolTip(tr("No clipping since the last reset · Click to reset peak hold"));
    connect(clipBadge_, &QPushButton::clicked, this, [this] {
        channelMeter_->resetClip();
        setClippedState(false);
    });

    controls->addWidget(previousTrack_);
    controls->addWidget(playPause_);
    controls->addWidget(stopButton_);
    controls->addWidget(nextTrack_);
    controls->addWidget(loopButton_);
    controls->addWidget(makeDivider(Qt::Vertical, transportBar, true));
    controls->addWidget(pointAButton_);
    controls->addWidget(pointBButton_);
    controls->addWidget(clearRegionButton_);
    controls->addWidget(makeDivider(Qt::Vertical, transportBar, true));
    layout->addWidget(transportBar);
    layout->addWidget(makeDivider(Qt::Horizontal, content));
    buildMonitorControls(controls, layout, content);
    buildPitchControls(controls, layout, content);
    buildRecordingControls(controls, transportBar);
    controls->addStretch(1);
    auto *gain = new QWidget(transportBar);
    auto *gainLayout = new QHBoxLayout(gain);
    gainLayout->setContentsMargins(0, 0, 0, 0);
    gainLayout->setSpacing(6);
    // The fader bottoms out at −60 dB, which still leaks quiet material; the
    // mute toggle silences the render without losing the fader position.
    muteButton_ = new QToolButton(gain);
    muteButton_->setProperty("flatAction", true);
    muteButton_->setProperty("accentRole", QStringLiteral("audio"));
    muteButton_->setCheckable(true);
    muteButton_->setToolTip(tr("Mute playback"));
    muteButton_->setAccessibleName(tr("Mute"));
    gainBar_ = new GainBar(gain);
    gainBar_->setMinimumWidth(160);
    gainLabel_ = new QLabel(gain);
    gainLabel_->setProperty("role", QStringLiteral("secondary"));
    gainLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    gainBar_->setValue(preferences_.volumeDb);
    refreshGainLabel();
    gainLayout->addWidget(muteButton_);
    gainLayout->addWidget(gainBar_, 1);
    gainLayout->addWidget(gainLabel_);
    gain->setMinimumWidth(metrics::scaled(246, font()));
    controls->addWidget(gain);
    controls->addWidget(clipBadge_);

    connect(playPause_, &QPushButton::clicked, this, &MainWindow::togglePlayback);
    connect(stopButton_, &QPushButton::clicked, this, &MainWindow::stopPlayback);
    connect(previousTrack_, &QPushButton::clicked, this, [this] { skipTrack(-1); });
    connect(nextTrack_, &QPushButton::clicked, this, [this] { skipTrack(1); });
    connect(muteButton_, &QToolButton::toggled, this, &MainWindow::setMuted);
    connect(loopButton_, &QToolButton::toggled, this, [this](bool enabled) {
        preferences_.loopPlayback = enabled;
        playback_->setLoop(enabled);
        profile_.savePreferences(preferences_);
        refreshIcons();
    });
    connect(pointAButton_, &QPushButton::clicked, this, &MainWindow::setLoopStartHere);
    connect(pointBButton_, &QPushButton::clicked, this, &MainWindow::setLoopEndHere);
    connect(clearRegionButton_, &QToolButton::clicked, this, &MainWindow::clearLoopRegion);
    // Dragging an A or B chip in the canvas moves that point alone; the
    // transport follows the drag so the loop can be heard while it is shaped.
    connect(waveform_, &WaveformView::loopPointsEdited, this, [this](qint64 startFrame, qint64 endFrame) {
        loopStart_ = startFrame;
        loopEnd_ = endFrame;
        applyLoopRegion();
        if (startFrame >= 0 && endFrame > startFrame)
            statusBar()->showMessage(tr("Loop region %1 – %2")
                .arg(timeText(waveform_->positionAtFrame(startFrame)),
                     timeText(waveform_->positionAtFrame(endFrame))), 1500);
        else if (startFrame >= 0)
            statusBar()->showMessage(tr("Loop start set to %1")
                .arg(timeText(waveform_->positionAtFrame(startFrame))), 1500);
    });
    connect(gainBar_, &GainBar::valueChanged, this, [this](int gain) {
        volumeDirty_ = true;
        preferences_.volumeDb = gain;
        playback_->setGain(gain);
        // Moving the fader is an explicit request to hear the new level.
        if (muted_)
            setMuted(false);
        refreshGainLabel();
    });
    connect(&peaks_, &QFutureWatcher<WaveformPeaks>::resultReadyAt, this, [this](int index) {
        const auto result = peaks_.resultAt(index);
        if (result.duration > 0 && duration_ == 0) {
            duration_ = result.duration;
            position_ = qMin(position_, duration_);
        }
        waveform_->setPeaks(result);
        waveform_->clearLoading();
        waveformReady_ = true;
        updateTransport();
    });
    connect(&peaks_, &QFutureWatcher<WaveformPeaks>::progressValueChanged, this, [this](int value) {
        if (!activities_[int(Activity::Waveform)].active)
            return;
        const int maximum = peaks_.progressMaximum();
        const int percent = maximum > 0 ? qBound(0, value * 100 / maximum, 100) : -1;
        waveform_->setLoading(tr("Analyzing waveform…"), percent);
        setActivity(Activity::Waveform, tr("Analyzing waveform…"), percent);
    });
    connect(&peaks_, &QFutureWatcher<WaveformPeaks>::finished, this, [this] {
        // setFuture() may deliver the previous, cancelled future while the
        // replacement is already running; that scan owns the strip now.
        if (peaks_.isRunning())
            return;
        waveform_->clearLoading();
        clearActivity(Activity::Waveform);
    });
    connect(&markers_, &QFutureWatcher<QList<AudioMarker>>::finished, this, [this] {
        const auto future = markers_.future();
        if (future.isFinished() && !future.isCanceled() && future.resultCount() > 0)
            waveform_->setMarkers(future.result());
    });
    connect(playback_, &Playback::opened, this, [this](quint64 request, int rate, int channels, int bits, qint64 duration,
                                                      qint64 frames) {
        if (request != playback_->request())
            return;
        duration_ = duration;
        playbackRate_ = rate;
        playbackChannels_ = channels;
        waveform_->setChannelCount(channels);
        waveform_->setTimeline(rate, frames);
        channelMeter_->setChannels(channels);
        if (position_ > duration_)
            position_ = 0;
        auto summary = tr("%1 Hz · %2 ch").arg(rate).arg(channels);
        if (bits > 0)
            summary += tr(" · %1 bit").arg(bits);
        format_->setText(summary);
        updateTransport();
    });
    connect(playback_, &Playback::started, this, [this](quint64 request) {
        if (request != playback_->request())
            return;
        if (auditionAwaitingOutput_) {
            trace(QStringLiteral("playback.first_output_submission"), monotonicNanoseconds() - auditionStarted_);
            auditionAwaitingOutput_ = false;
        }
        files_->setPlayingPath(playingPath_);
    });
    connect(playback_, &Playback::seeked, this, [this](quint64 request) {
        if (request == playback_->request() && pendingSeeks_ > 0)
            --pendingSeeks_;
    });
    connect(playback_, &Playback::progress, this, [this](quint64 request, qint64 position, float, bool clipped) {
        if (request != playback_->request() || pendingSeeks_ > 0)
            return;
        position_ = position;
        if (clipped && isVisible())
            setClippedState(true);
        // The transport redraws the playhead; at the decoder's tick rate that
        // is a 50 Hz animation. Reduced motion keeps the clock but moves the
        // playhead ten times a second, which reads as a jump, not a glide.
        if (motionReduced(preferences_.motion) && progressClock_.isValid() && progressClock_.elapsed() < 100)
            return;
        progressClock_.restart();
        updateTransport();
    });
    connect(playback_, &Playback::channelPeaks, this, [this](quint64 request, const QList<float> &peaks) {
        if (request != playback_->request())
            return;
        if (motionReduced(preferences_.motion) && meterClock_.isValid() && meterClock_.elapsed() < 100)
            return;
        meterClock_.restart();
        channelMeter_->setLevels(peaks);
    });
    connect(playback_, &Playback::spectrumChanged, this, [this](quint64 request, const SpectrumFrame &spectrum) {
        if (request == playback_->request() && visualization_->currentWidget() == spectrum_ && isVisible() && !isMinimized())
            spectrum_->setSpectrum(spectrum);
    });
    connect(playback_, &Playback::ended, this, [this](quint64 request) {
        if (request == playback_->request()) {
            pendingSeeks_ = 0;
            const bool triggered = std::exchange(triggeredPlayback_, false);
            activePlayback_ = false;
            pausedPlayback_ = false;
            files_->setPlayingPath({});
            channelMeter_->reset();
            updateTransport();
            if (!triggered)
                advancePlayback();
            if (!isVisible())
                playback_->releaseIdle();
        }
    });
    connect(playback_, &Playback::failed, this, [this](quint64 request, const QString &message) {
        if (request == playback_->request()) {
            pendingSeeks_ = 0;
            triggeredPlayback_ = false;
            activePlayback_ = false;
            pausedPlayback_ = false;
            files_->setPlayingPath({});
            channelMeter_->reset();
            updateTransport();
            showStatusError(message);
            if (!isVisible())
                playback_->releaseIdle();
        }
    });
}

void MainWindow::buildMonitorControls(QHBoxLayout *controls, QVBoxLayout *layout, QWidget *content)
{
    monitorButton_ = new QToolButton(content);
    auto *monitor = monitorButton_;
    monitor->setText(tr("Monitor"));
    monitor->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    monitor->setPopupMode(QToolButton::InstantPopup);
    auto *monitorMenu = new QMenu(monitor);
    monitor->setMenu(monitorMenu);
    auto *monitorModes = new QActionGroup(monitorMenu);
    const std::array monitoringModes{
        std::pair{tr("Stereo"), MonitorMode::Stereo},
        std::pair{tr("Mono Sum"), MonitorMode::MonoSum},
        std::pair{tr("L–R Difference"), MonitorMode::Difference},
        std::pair{tr("Mid Left, Side Right"), MonitorMode::MidSide},
    };
    for (const auto &[label, mode] : monitoringModes) {
        auto *action = monitorMenu->addAction(label);
        action->setCheckable(true);
        action->setData(static_cast<int>(mode));
        monitorModes->addAction(action);
        action->setChecked(mode == MonitorMode::Stereo);
    }
    monitorMenu->addSeparator();
    auto *invertLeft = monitorMenu->addAction(tr("Invert Left Polarity"));
    auto *invertRight = monitorMenu->addAction(tr("Invert Right Polarity"));
    auto *crossfeed = monitorMenu->addAction(tr("Headphone Crossfeed"));
    auto *dim = monitorMenu->addAction(tr("Dim"));
    auto *direct = monitorMenu->addAction(tr("Direct Multichannel"));
    for (auto *action : {invertLeft, invertRight, crossfeed, dim, direct})
        action->setCheckable(true);
    auto *solo = monitorMenu->addMenu(tr("Solo Source Channel"));
    auto *soloGroup = new QActionGroup(solo);
    solo->setEnabled(false);
    auto *dimMenu = monitorMenu->addMenu(tr("Dim Level"));
    auto *dimLevels = new QActionGroup(dimMenu);
    const auto applyMonitor = [this, monitorModes, invertLeft, invertRight, crossfeed, dim, direct, soloGroup] {
        const auto mode = static_cast<MonitorMode>(monitorModes->checkedAction()->data().toInt());
        crossfeed->setEnabled(mode == MonitorMode::Stereo);
        direct->setEnabled(mode == MonitorMode::Stereo && !crossfeed->isChecked());
        const auto *soloAction = soloGroup->checkedAction();
        playback_->setMonitorSettings({mode, preferences_.monitorDim, invertLeft->isChecked(), invertRight->isChecked(),
                                       dim->isChecked(), crossfeed->isChecked(), direct->isChecked(),
                                       soloAction ? soloAction->data().toInt() : -1});
    };
    const std::array dimOptions{
        std::pair{tr("−12 dB"), MonitorDim::Minus12},
        std::pair{tr("−20 dB"), MonitorDim::Minus20},
    };
    for (const auto &[label, level] : dimOptions) {
        auto *action = dimMenu->addAction(label);
        action->setCheckable(true);
        dimLevels->addAction(action);
        action->setChecked(level == preferences_.monitorDim);
        connect(action, &QAction::triggered, this, [this, applyMonitor, level] {
            preferences_.monitorDim = level;
            profile_.savePreferences(preferences_);
            applyMonitor();
        });
    }
    connect(monitorModes, &QActionGroup::triggered, this, applyMonitor);
    connect(soloGroup, &QActionGroup::triggered, this, applyMonitor);
    for (auto *action : {invertLeft, invertRight, crossfeed, dim, direct})
        connect(action, &QAction::toggled, this, applyMonitor);
    connect(playback_, &Playback::opened, this, [this, solo, soloGroup](quint64 request, int, int channels) {
        if (request != playback_->request())
            return;
        const int soloed = playback_->monitorSettings().soloChannel;
        solo->clear();
        solo->setEnabled(channels > 1);
        if (channels < 2)
            return;
        const auto addChannel = [solo, soloGroup, soloed](const QString &text, int channel) {
            auto *action = solo->addAction(text);
            action->setData(channel);
            action->setCheckable(true);
            soloGroup->addAction(action);
            action->setChecked(channel == soloed);
        };
        addChannel(tr("All Channels"), -1);
        for (int channel = 0; channel < channels; ++channel)
            addChannel(tr("Channel %1").arg(channel + 1), channel);
    });
    auto *outputDetails = monitorMenu->addAction(tr("Audio Output Details…"));
    connect(outputDetails, &QAction::triggered, this, [this, outputDetails] {
        auto *dialog = new QMessageBox(QMessageBox::Information, tr("Audio Output"),
                                       outputDetails->data().toString(), QMessageBox::Ok, this);
        dialog->setTextFormat(Qt::PlainText);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->open();
    });
    outputDetails->setEnabled(false);
    outputStatus_ = new QLabel(statusBar());
    auto *outputStatus = outputStatus_;
    outputStatus->setProperty("role", QStringLiteral("muted"));
    outputStatus->setContentsMargins(6, 0, 6, 0);
    outputStatus->hide();
    statusBar()->addPermanentWidget(outputStatus);
    connect(playback_, &Playback::outputRoutingChanged, this,
            [this, monitor, outputStatus, outputDetails](quint64 request, int channels, const QString &description, const QString &backend) {
        if (request != playback_->request())
            return;
        const auto tooltip = channels > 0
            ? QStringLiteral("<p>%1</p>").arg(description.toHtmlEscaped().replace(u'\n', QStringLiteral("<br>"))) : QString{};
        monitor->setToolTip(tooltip);
        outputStatus->setText(backend);
        outputStatus->setToolTip(tooltip);
        outputStatus->setVisible(channels > 0);
        outputDetails->setData(description);
        outputDetails->setEnabled(channels > 0);
    });
    applyMonitor();
    controls->addWidget(monitor);

    monitorMenu->addSeparator();
    auto *showLoudness = monitorMenu->addAction(tr("Show Loudness Meter"));
    showLoudness->setCheckable(true);
    auto *relativeLoudness = monitorMenu->addAction(tr("Relative Loudness (0 LU at −23 LUFS)"));
    relativeLoudness->setCheckable(true);
    auto *loudnessWrap = new QWidget(content);
    loudnessWrap->setProperty("surface", QStringLiteral("secondary"));
    auto *loudnessWrapLayout = new QVBoxLayout(loudnessWrap);
    loudnessWrapLayout->setContentsMargins(0, 0, 0, 0);
    loudnessWrapLayout->setSpacing(0);

    auto *loudnessPanel = new QWidget(loudnessWrap);
    loudnessPanel->setProperty("surface", QStringLiteral("secondary"));
    auto *loudnessLayout = new QGridLayout(loudnessPanel);
    loudnessLayout->setContentsMargins(10, 6, 10, 6);
    loudnessLayout->setHorizontalSpacing(14);
    loudnessLayout->setVerticalSpacing(2);
    const std::array loudnessLabels{tr("Momentary"), tr("Short-term"), tr("Integrated"), tr("Range"), tr("True Peak"),
                                    tr("Phase Correlation")};
    std::array<QLabel *, loudnessLabels.size() - 1> loudnessValues{};
    for (int index = 0; index < static_cast<int>(loudnessLabels.size()); ++index) {
        auto *label = new QLabel(loudnessLabels[index], loudnessPanel);
        label->setProperty("role", QStringLiteral("muted"));
        loudnessLayout->addWidget(label, 0, index);
        if (index < static_cast<int>(loudnessValues.size())) {
            auto *value = new QLabel(tr("—"), loudnessPanel);
            value->setAccessibleName(loudnessLabels[index]);
            loudnessLayout->addWidget(value, 1, index);
            loudnessValues[index] = value;
            loudnessNumericLabels_.append(value);
        }
    }
    auto *correlation = new PhaseCorrelationBar(loudnessPanel);
    correlationMeter_ = correlation;
    correlation->setAccessibleName(loudnessLabels.back());
    correlation->setToolTip(tr("−1 opposite polarity · 0 uncorrelated · +1 in phase"));
    loudnessLayout->addWidget(correlation, 1, loudnessLabels.size() - 1);
    auto *resetLoudness = new QPushButton(tr("Reset"), loudnessPanel);
    resetLoudness->setToolTip(tr("Reset Loudness Meter"));
    loudnessLayout->addWidget(resetLoudness, 0, loudnessLabels.size(), 2, 1);
    loudnessWrapLayout->addWidget(loudnessPanel);
    loudnessWrapLayout->addWidget(makeDivider(Qt::Horizontal, loudnessWrap));
    const auto showReading = [this, loudnessValues, correlation, relativeLoudness](const LoudnessFrame &reading) {
        const QLocale locale;
        const auto format = [&](double value, int decimals) {
            if (std::isnan(value))
                return tr("—");
            if (std::isinf(value))
                return tr("−∞");
            return locale.toString(value, 'f', decimals);
        };
        const bool relative = relativeLoudness->isChecked();
        const double offset = relative ? 23 : 0;
        const auto loudnessUnit = relative ? tr("%1 LU") : tr("%1 LUFS");
        const auto rangeUnit = std::isfinite(reading.range) && !reading.rangeStable ? tr("≈%1 LU") : tr("%1 LU");
        const std::array values{reading.momentary + offset, reading.shortTerm + offset, reading.integrated + offset,
                                reading.range, reading.truePeak};
        const std::array units{loudnessUnit, loudnessUnit, loudnessUnit, rangeUnit, tr("%1 dBTP")};
        for (std::size_t index = 0; index < values.size(); ++index)
            loudnessValues[index]->setText(units[index].arg(format(values[index], 1)));
        correlation->setReading(reading.correlation, format(reading.correlation, 2));
    };
    showReading({});
    loudnessValues[3]->setToolTip(tr("Loudness range is provisional during the first 60 seconds."));
    loudnessWrap->hide();
    layout->addWidget(loudnessWrap);
    const auto latestReading = std::make_shared<LoudnessFrame>();
    const auto clearReading = [latestReading, showReading] {
        *latestReading = {};
        showReading(*latestReading);
    };
    connect(relativeLoudness, &QAction::toggled, this, [latestReading, showReading] { showReading(*latestReading); });
    connect(showLoudness, &QAction::toggled, this, [this, loudnessWrap, clearReading](bool visible) {
        clearReading();
        loudnessWrap->setVisible(visible);
        playback_->setLoudnessEnabled(visible);
        preferences_.loudnessPanelVisible = visible;
        if (!profile_.savePreferences(preferences_))
            showStatusError(tr("Could not save preferences."));
    });
    {
        // Reopen the drawer at the remembered state without treating the
        // restore itself as a user change that writes preferences back.
        const QSignalBlocker blocked(showLoudness);
        showLoudness->setChecked(preferences_.loudnessPanelVisible);
    }
    loudnessWrap->setVisible(preferences_.loudnessPanelVisible);
    if (preferences_.loudnessPanelVisible)
        playback_->setLoudnessEnabled(true);
    connect(resetLoudness, &QPushButton::clicked, this, [this, clearReading] {
        clearReading();
        playback_->resetLoudness();
    });
    connect(playback_, &Playback::loudnessChanged, this, [this, showLoudness, latestReading, showReading](
        quint64 request, const LoudnessFrame &reading) {
        if (request == playback_->request() && showLoudness->isChecked()) {
            *latestReading = reading;
            showReading(*latestReading);
        }
    });
}

void MainWindow::updateSpectrumCapture()
{
    if (!spectrum_)
        return;
    const bool visible = visualization_->currentWidget() == spectrum_ && isVisible() && !isMinimized();
    playback_->setSpectrumEnabled(visible);
    if (!visible)
        spectrum_->setSpectrum({});
    if (detailTimer_)
        scheduleWaveformDetail();
}

void MainWindow::buildPitchControls(QHBoxLayout *controls, QVBoxLayout *layout, QWidget *content)
{
    pitchToggle_ = new QToolButton(content);
    auto *toggle = pitchToggle_;
    toggle->setText(tr("Pitch / Speed"));
    toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    toggle->setCheckable(true);
    controls->addWidget(toggle);

    auto *wrap = new QWidget(content);
    wrap->setProperty("surface", QStringLiteral("secondary"));
    auto *wrapLayout = new QVBoxLayout(wrap);
    wrapLayout->setContentsMargins(0, 0, 0, 0);
    wrapLayout->setSpacing(0);

    auto *panel = new QWidget(wrap);
    panel->setProperty("surface", QStringLiteral("secondary"));
    auto *options = new QHBoxLayout(panel);
    options->setContentsMargins(10, 5, 10, 5);
    options->setSpacing(8);
    const auto addAdjustment = [this, panel, options](const QString &name, const QString &unit, int minimum,
                                                      int maximum, int initial) {
        auto *label = new QLabel(name, panel);
        label->setProperty("role", QStringLiteral("muted"));
        auto *spin = new PitchSpinBox(panel);
        spin->setRange(minimum, maximum);
        spin->setSuffix(unit);
        spin->setValue(initial);
        spin->setKeyboardTracking(false);
        spin->setAccessibleName(name);
        spin->setToolTip(tr("Scroll or middle-drag to adjust."));
        spin->installEventFilter(this);
        if (auto *edit = spin->findChild<QLineEdit *>(QString(), Qt::FindDirectChildrenOnly))
            edit->installEventFilter(this);
        options->addWidget(label);
        options->addWidget(spin);
        return spin;
    };
    pitchSemitones_ = addAdjustment(tr("Pitch"), tr(" st"), -24, 24, 0);
    pitchCents_ = addAdjustment(tr("Fine"), tr(" ct"), -99, 99, 0);
    speedPercent_ = addAdjustment(tr("Speed"), tr("%"), 25, 400, 100);
    auto *reset = new QPushButton(tr("Reset"), panel);
    reset->setToolTip(tr("Reset Pitch / Speed"));
    lockPitchSpeed_ = new QCheckBox(tr("Lock Across Files"), panel);
    exportPitchSpeed_ = new QCheckBox(tr("Apply to Exports"), panel);
    options->addWidget(reset);
    options->addWidget(lockPitchSpeed_);
    options->addWidget(exportPitchSpeed_);
    options->addStretch();
    wrapLayout->addWidget(panel);
    wrapLayout->addWidget(makeDivider(Qt::Horizontal, wrap));
    wrap->hide();
    layout->addWidget(wrap);
    connect(toggle, &QToolButton::toggled, this, [this, wrap](bool visible) {
        wrap->setVisible(visible);
        preferences_.pitchPanelVisible = visible;
        refreshIcons();
        if (!profile_.savePreferences(preferences_))
            showStatusError(tr("Could not save preferences."));
    });
    {
        const QSignalBlocker blocked(toggle);
        toggle->setChecked(preferences_.pitchPanelVisible);
    }
    wrap->setVisible(preferences_.pitchPanelVisible);
    applyPitchSpeed_ = new QTimer(this);
    applyPitchSpeed_->setSingleShot(true);
    applyPitchSpeed_->setInterval(45);
    connect(applyPitchSpeed_, &QTimer::timeout, this, &MainWindow::updatePitchSpeed);
    for (auto *spin : {pitchSemitones_, pitchCents_, speedPercent_})
        connect(spin, &QSpinBox::valueChanged, this, [this] { applyPitchSpeed_->start(); });
    connect(reset, &QPushButton::clicked, this, [this] {
        pitchSemitones_->setValue(0);
        pitchCents_->setValue(0);
        speedPercent_->setValue(100);
        updatePitchSpeed();
    });
}

void MainWindow::updatePitchSpeed()
{
    applyPitchSpeed_->stop();
    playback_->setPitchSpeed({pitchSemitones_->value(), pitchCents_->value(), speedPercent_->value()});
}

void MainWindow::buildRecordingControls(QHBoxLayout *controls, QWidget *content)
{
    recordButton_ = new QToolButton(content);
    auto *button = recordButton_;
    button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    button->setProperty("accentRole", QStringLiteral("danger"));
    recordPlayback_ = new QAction(tr("Record Playback"), button);
    recordPlayback_->setToolTip(tr("Record Playback"));
    // Ctrl+R is the record gesture in audio tools, but some desktops also map
    // Refresh to it. Claim it only when Refresh does not, so a fresh profile
    // never opens with a conflict that the user did not create.
    const QKeySequence recordKey(Qt::CTRL | Qt::Key_R);
    const auto refreshKeys = shortcutKeys(ShortcutBinding{QStringLiteral("refresh"), QString{}, refreshDefaultKeys()},
                                          preferences_.shortcuts);
    bindShortcut(QStringLiteral("record_playback"), recordPlayback_,
                 refreshKeys.contains(recordKey) ? QList<QKeySequence>{} : QList<QKeySequence>{recordKey});
    // The button only holds the action; adding it to the window is what gives
    // the chord a window-wide context to fire in.
    recordPlayback_->setShortcutContext(Qt::WindowShortcut);
    addAction(recordPlayback_);
    button->setDefaultAction(recordPlayback_);
    button->setPopupMode(QToolButton::MenuButtonPopup);
    auto *menu = new QMenu(button);
    button->setMenu(menu);
    controls->addWidget(button);

    const auto availableFolder = [this] {
        if (!preferences_.recordingDirectory.isEmpty())
            return preferences_.recordingDirectory;
        const auto music = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
        return QFileInfo(music).isDir() ? music : QDir::homePath();
    };
    menu->addAction(tr("Choose Recording Folder…"), this, [this, availableFolder] {
        const auto chosen = QFileDialog::getExistingDirectory(this, tr("Choose Recording Folder"), availableFolder());
        if (!chosen.isEmpty()) {
            preferences_.recordingDirectory = chosen;
            if (!profile_.savePreferences(preferences_))
                showStatusError(tr("Could not save the recording folder preference."));
        }
    });
    auto *format = new QActionGroup(menu);
    for (const auto &[label, encoding] : {std::pair{tr("WAV (32-bit Float)"), RecordingFormat::Wave},
                                          std::pair{tr("FLAC (24-bit)"), RecordingFormat::Flac}}) {
        auto *action = menu->addAction(label);
        format->addAction(action);
        action->setCheckable(true);
        action->setChecked(preferences_.recordingFormat == encoding);
        connect(action, &QAction::triggered, this, [this, encoding] {
            preferences_.recordingFormat = encoding;
            if (!profile_.savePreferences(preferences_))
                showStatusError(tr("Could not save the recording format preference."));
        });
    }

    connect(recordPlayback_, &QAction::triggered, this, [this, availableFolder] {
        if (recording_) {
            playback_->stopRecording();
            return;
        }
        if (!activePlayback_ || pausedPlayback_) {
            statusBar()->showMessage(tr("Start playback before recording."), 5000);
            return;
        }
        recording_ = true;
        recordedFrames_ = 0;
        setActivity(Activity::Recording, tr("Recording 00:00 · 0 B"), -1);
        const auto time = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH-mm-ss"));
        const auto stem = QFileInfo(playingPath_).completeBaseName().toStdU32String();
        const auto filename = QString::fromUcs4(stem.data(), qMin<qsizetype>(45, stem.size()));
        const auto name = tr("%1 - Recording %2").arg(filename, time);
        playback_->startRecording({availableFolder(), name, preferences_.recordingFormat});
        updateTransport();
    });
    connect(playback_, &Playback::recordingFinishing, this, [this] {
        recordingFinishing_ = true;
        setActivity(Activity::Recording, tr("Finalizing recording…"), -1);
        updateTransport();
    });
    connect(playback_, &Playback::recordingProgress, this, [this](qint64 frames) {
        if (!recording_)
            return;
        recordedFrames_ = frames;
        const double seconds = playbackRate_ > 0 ? double(frames) / playbackRate_ : 0;
        // The profile's format fixes the depth the writer uses, so the size is
        // a straight frame count rather than a guess at the encoder's overhead.
        const int bits = preferences_.recordingFormat == RecordingFormat::Flac ? 24 : 32;
        const qint64 bytes = playbackChannels_ > 0 ? frames * playbackChannels_ * (bits / 8) : 0;
        setActivity(Activity::Recording, tr("Recording %1 · %2")
            .arg(clockText(seconds, 0), QLocale().formattedDataSize(bytes)), -1);
    });
    connect(playback_, &Playback::recordingFinished, this, [this](const QString &path, const QString &error) {
        recording_ = false;
        recordingFinishing_ = false;
        recordedFrames_ = 0;
        clearActivity(Activity::Recording);
        updateTransport();
        if (path.isEmpty()) {
            showStatusError(error.isEmpty() ? tr("The recording could not be saved.") : error);
            return;
        }
        if (!error.isEmpty())
            showStatusError(tr("%1 Saved to %2").arg(error, QDir::toNativeSeparators(path)));
        if (!openingFiles_ && QFileInfo(path).absolutePath() == session_.directory)
            refresh();
        if (error.isEmpty())
            statusBar()->showMessage(tr("Saved recording to %1").arg(QDir::toNativeSeparators(path)), 10000);
    });
}

void MainWindow::showEvent(QShowEvent *event)
{
    QMainWindow::showEvent(event);
    updateSpectrumCapture();
    updateFramelessOverlays();
}

void MainWindow::hideEvent(QHideEvent *event)
{
    QMainWindow::hideEvent(event);
    updateSpectrumCapture();
}

void MainWindow::changeEvent(QEvent *event)
{
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange) {
        updateSpectrumCapture();
        updateFramelessOverlays();
        if (winMax_)
            refreshIcons();
    } else if (event->type() == QEvent::StyleChange && batch_) {
        // Re-polishing a style sheet resets widget fonts to the application
        // default, so the reader's typography has to be laid back over it.
        applyFonts();
    }
}

void MainWindow::resizeEvent(QResizeEvent *event)
{
    QMainWindow::resizeEvent(event);
    applyCanvasHeight();
    updateFramelessOverlays();
}

bool MainWindow::eventFilter(QObject *object, QEvent *event)
{
    if (frameless_ && object == menuBar()) {
        // A borderless frame has no title bar; the blank stretch of the menu
        // bar becomes the drag surface, and a quick second press there
        // toggles maximize instead of starting another move.
        if (event->type() == QEvent::MouseButtonPress) {
            auto *press = static_cast<QMouseEvent *>(event);
            const auto position = press->position().toPoint();
            if (press->button() == Qt::LeftButton && !menuBar()->actionAt(position)) {
                const bool doubleClick = menuBarClick_.isValid()
                    && menuBarClick_.elapsed() <= QApplication::doubleClickInterval()
                    && (position - menuBarClickPos_).manhattanLength() <= QApplication::startDragDistance();
                if (doubleClick) {
                    menuBarClick_.invalidate();
                    isMaximized() ? showNormal() : showMaximized();
                    refreshIcons();
                } else {
                    menuBarClick_.restart();
                    menuBarClickPos_ = position;
                    if (auto *handle = windowHandle())
                        handle->startSystemMove();
                }
                return true;
            }
        }
    }
    if (event->type() == QEvent::ShortcutOverride && playPauseAction_) {
        // A spin box forwards keys to an internal line edit that claims Space as
        // text input even though its validator rejects it. Release the key so the
        // window-level play/pause shortcut still fires from these controls.
        auto *key = static_cast<QKeyEvent *>(event);
        const auto shortcuts = playPauseAction_->shortcuts();
        const bool spacePlays = key->key() == Qt::Key_Space && key->modifiers() == Qt::NoModifier
            && std::any_of(shortcuts.cbegin(), shortcuts.cend(), [](const QKeySequence &sequence) {
                   return sequence.count() == 1 && sequence[0].key() == Qt::Key_Space
                       && sequence[0].keyboardModifiers() == Qt::NoModifier;
               });
        if (spacePlays && qobject_cast<QAbstractSpinBox *>(object->parent())) {
            event->ignore();
            return true;
        }
    }
    if (table_ && object == table_->viewport() && (event->type() == QEvent::DragEnter
        || event->type() == QEvent::DragMove || event->type() == QEvent::Drop)) {
        auto *drop = static_cast<QDropEvent *>(event);
        if (drop->source() == waveform_ && drop->mimeData()->hasUrls()) {
            drop->acceptProposedAction();
            if (event->type() == QEvent::Drop) {
                const auto path = drop->mimeData()->urls().constFirst().toLocalFile();
                QTimer::singleShot(0, this, [this, path] { openFiles({path}); });
            }
            return true;
        }
    }
    if (event->type() == QEvent::KeyPress && (object == search_ || object == table_)) {
        const auto &key = *static_cast<QKeyEvent *>(event);
        if (object == search_ && key.key() == Qt::Key_Space && key.modifiers().testFlag(Qt::ControlModifier)
            && completion_) {
            // Ctrl+Space asks for the vocabulary on purpose, including from an
            // empty field where no prefix could have opened the popup.
            const auto position = search_->cursorPosition();
            const auto start = completionStart(search_->text(), position);
            completion_->setCompletionPrefix(search_->text().mid(start, position - start));
            completion_->complete();
            return true;
        }
        if (object == table_ && key.matches(QKeySequence::SelectAll)) {
            table_->selectionModel()->select(filtered_->matchingSelection(), QItemSelectionModel::ClearAndSelect);
            return true;
        }
        if (object == table_ && key.key() == Qt::Key_Tab && key.modifiers() == Qt::NoModifier) {
            search_->setFocus(Qt::TabFocusReason);
            return true;
        }
        const bool forward = key.key() == Qt::Key_Down;
        if (key.modifiers() == Qt::NoModifier && (forward || (object == table_ && key.key() == Qt::Key_Up))) {
            auto next = object == search_ ? filtered_->matchIndex(0)
                : filtered_->adjacentMatch(table_->currentIndex(), forward);
            while (next.isValid() && next.data(FileModel::offlineRole).toBool())
                next = filtered_->adjacentMatch(next, forward);
            if (next.isValid()) {
                table_->setFocus(Qt::ShortcutFocusReason);
                table_->setCurrentIndex(next);
                playSelection(false);
            }
            return true;
        }
    }
    if (table_ && tableDelegate_ && object == table_->viewport()) {
        const auto repaintRow = [this](int row) {
            if (row < 0)
                return;
            const int height = table_->rowHeight(row);
            if (height <= 0)
                return;
            table_->viewport()->update(QRect(0, table_->rowViewportPosition(row),
                                             table_->viewport()->width(), height));
        };
        if (event->type() == QEvent::MouseMove) {
            const auto *mouse = static_cast<QMouseEvent *>(event);
            const int row = table_->indexAt(mouse->position().toPoint()).row();
            if (row != tableDelegate_->hoveredRow()) {
                const int previous = tableDelegate_->hoveredRow();
                tableDelegate_->setHoveredRow(row);
                repaintRow(previous);
                repaintRow(row);
            }
        } else if (event->type() == QEvent::Leave) {
            if (tableDelegate_->hoveredRow() != -1) {
                const int previous = tableDelegate_->hoveredRow();
                tableDelegate_->setHoveredRow(-1);
                repaintRow(previous);
            }
        }
    }
    if ((event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick
         || event->type() == QEvent::MouseButtonRelease) && table_ && object == table_->viewport()) {
        const auto *mouse = static_cast<QMouseEvent *>(event);
        mouseAuditions_ = mouse->button() == Qt::LeftButton && mouse->modifiers() == Qt::NoModifier;
        if (event->type() == QEvent::MouseButtonRelease)
            QTimer::singleShot(0, this, [this] { mouseAuditions_ = false; });
    }
    if ((object == pitchSemitones_ || object == pitchCents_ || object == speedPercent_) && event->type() == QEvent::Wheel) {
        const auto *wheel = static_cast<QWheelEvent *>(event);
        auto *spin = static_cast<QSpinBox *>(object);
        if (wheel->angleDelta().y() > 0)
            spin->stepUp();
        else if (wheel->angleDelta().y() < 0)
            spin->stepDown();
        return true;
    }
    return QMainWindow::eventFilter(object, event);
}

void MainWindow::playSelection(bool restart)
{
    const auto path = selectedPath();
    if (!path.isEmpty())
        audition(path, restart);
}

void MainWindow::playSelectionOnce()
{
    const auto range = waveform_->selection();
    if (!range.valid() || playingPath_.isEmpty())
        return;
    // A one-shot audition of the selection, without touching the loop points:
    // the worker fades the slice in and out and stops at its end.
    audition(playingPath_, true, range);
}

void MainWindow::setLoopStartHere()
{
    if (duration_ <= 0 || position_ >= duration_)
        return;
    const auto frame = waveform_->frameAtPosition(position_);
    if (frame < 0)
        return;
    loopStart_ = frame;
    // B survives an A press: only a B that would now sit on or before A is
    // dropped, so either point can be re-taken on its own.
    if (loopEnd_ >= 0 && loopEnd_ <= loopStart_)
        loopEnd_ = -1;
    applyLoopRegion();
    if (loopEnd_ > loopStart_)
        statusBar()->showMessage(tr("Loop region %1 – %2")
            .arg(timeText(waveform_->positionAtFrame(loopStart_)),
                 timeText(waveform_->positionAtFrame(loopEnd_))), 2000);
    else
        statusBar()->showMessage(tr("Loop start set to %1")
            .arg(timeText(waveform_->positionAtFrame(loopStart_))), 2000);
}

void MainWindow::setLoopEndHere()
{
    if (duration_ <= 0 || position_ <= 0)
        return;
    const auto frame = waveform_->frameAtPosition(position_);
    if (frame < 0)
        return;
    if (loopStart_ < 0) {
        statusBar()->showMessage(tr("Set A before B to define a loop."), 2500);
        return;
    }
    if (frame <= loopStart_) {
        statusBar()->showMessage(tr("B has to lie after A; move the playhead or re-take A."), 2500);
        return;
    }
    loopEnd_ = frame;
    applyLoopRegion();
    statusBar()->showMessage(tr("Loop region %1 – %2")
        .arg(timeText(waveform_->positionAtFrame(loopStart_)),
             timeText(waveform_->positionAtFrame(loopEnd_))), 2000);
}

void MainWindow::clearLoopRegion()
{
    loopStart_ = -1;
    loopEnd_ = -1;
    applyLoopRegion();
}

void MainWindow::applyLoopRegion()
{
    const bool hasStart = loopStart_ >= 0;
    const bool hasEnd = hasStart && loopEnd_ > loopStart_;
    // Frames drive the loop: the canvas and the worker both address source
    // frames, so a region shaped at sample level survives the round trip
    // through the transport's millisecond readout.
    playback_->setSelectionLoop(hasEnd ? FrameRange{loopStart_, loopEnd_} : FrameRange{});
    waveform_->setLoopPoints(hasStart ? loopStart_ : -1, hasEnd ? loopEnd_ : -1);
    if (pointAButton_)
        pointAButton_->setChecked(hasStart);
    if (pointBButton_)
        pointBButton_->setChecked(hasEnd);
}

void MainWindow::audition(const QString &path, bool restart, std::optional<FrameRange> triggerRange)
{
    pendingSeeks_ = 0;
    clearStatusError();
    if (globalMode_ && files_->indexForPath(path).data(FileModel::offlineRole).toBool()) {
        statusBar()->showMessage(tr("This file is offline."), 5000);
        return;
    }
    if (path == playingPath_ && activePlayback_ && !restart) {
        if (pausedPlayback_)
            togglePlayback();
        return;
    }
    const bool changed = path != playingPath_;
    if (changed && !lockPitchSpeed_->isChecked()) {
        pitchSemitones_->setValue(0);
        pitchCents_->setValue(0);
        speedPercent_->setValue(100);
    }
    applyPitchSpeed_->stop();
    if (restart || (changed && !preferences_.keepPlaybackPosition))
        position_ = 0;
    if (changed) {
        snappedPoints_.cancel();
        if (clipDragFolder_)
            clipExport_.cancel();
        duration_ = 0;
        loopStart_ = -1;
        loopEnd_ = -1;
        pointAButton_->setChecked(false);
        pointBButton_->setChecked(false);
        format_->setText(tr("—"));
        files_->setPlayingPath({});
        resetWaveformTimeline();
        waveformReady_ = false;
        channelMeter_->reset();
    }
    playingPath_ = path;
    triggeredPlayback_ = triggerRange.has_value();
    activePlayback_ = true;
    pausedPlayback_ = false;
    setClippedState(false);
    auditionStarted_ = monotonicNanoseconds();
    auditionAwaitingOutput_ = true;
    const PitchSpeedSettings pitch{pitchSemitones_->value(), pitchCents_->value(), speedPercent_->value()};
    if (triggerRange)
        playback_->trigger(path, *triggerRange, pitch, !changed);
    else
        playback_->audition(path, position_, !changed, pitch);
    if (!waveformReady_ && isVisible())
        loadWaveform();
    updateTransport();
}

void MainWindow::togglePlayback()
{
    if (activePlayback_) {
        pausedPlayback_ = !pausedPlayback_;
        playback_->setPaused(pausedPlayback_);
        if (pausedPlayback_)
            channelMeter_->reset();
    } else {
        const auto selected = selectedPath();
        const auto path = selected.isEmpty() ? playingPath_ : selected;
        if (!path.isEmpty())
            audition(path, false);
    }
    updateTransport();
}

void MainWindow::stopPlayback()
{
    pendingSeeks_ = 0;
    triggeredPlayback_ = false;
    playback_->stop();
    spectrum_->setSpectrum({});
    activePlayback_ = false;
    pausedPlayback_ = false;
    files_->setPlayingPath({});
    position_ = 0;
    channelMeter_->reset();
    setClippedState(false);
    updateTransport();
}

void MainWindow::openTriggerMapping()
{
    if (mappingDialog_) {
        mappingDialog_->show();
        mappingDialog_->raise();
        mappingDialog_->activateWindow();
        return;
    }
    struct Sound
    {
        QString path;
        QString name;
        FrameRange range;
    };
    struct Mapping
    {
        QList<Sound> files;
        QList<Sound> slices;
        QString slicePath;
    };
    // The window stays open while the main surface keeps working, so the
    // sounds it maps are held by value instead of by reference to this frame.
    const auto model = std::make_shared<Mapping>();
    model->slicePath = playingPath_;
    static const QString keys = QStringLiteral("ASDFGHJKLQWERTYUIOPZXCVBNM");
    const auto selected = selectedFiles();
    if (selected.size() > 1 || globalMode_) {
        for (const auto &file : selected) {
            if (model->files.size() == keys.size())
                break;
            if (!file.offline)
                model->files.append({file.path, QFileInfo(file.path).fileName(), {}});
        }
    } else {
        for (int row = 0; row < qMin(filtered_->matchCount(), int(keys.size())); ++row) {
            const auto source = filtered_->mapToSource(filtered_->matchIndex(row));
            if (!source.isValid())
                continue;
            const auto &file = files_->files().at(source.row());
            model->files.append({file.path, QFileInfo(file.path).fileName(), {}});
        }
    }
    if (!model->slicePath.isEmpty()) {
        const auto ranges = waveform_->sliceRanges();
        for (qsizetype index = 0; index < qMin(ranges.size(), keys.size()); ++index)
            model->slices.append({model->slicePath, tr("Slice %1").arg(index + 1), ranges.at(index)});
    }
    if (model->files.isEmpty() && model->slices.isEmpty()) {
        statusBar()->showMessage(tr("There are no files or slices to map."), 5000);
        return;
    }
    if (!midi_)
        midi_ = new MidiInput(this);
    auto *dialog = new QDialog(this);
    dialog->setWindowTitle(tr("Instant Mapping"));
    dialog->setWindowModality(Qt::NonModal);
    dialog->resize(510, 420);
    mappingDialog_ = dialog;
    auto *layout = new QVBoxLayout(dialog);
    auto *options = new QFormLayout;
    auto *sources = new QComboBox(dialog);
    if (!model->files.isEmpty())
        sources->addItem(tr("Files"), false);
    sources->addItem(tr("Temporary Slices"), true);
    options->addRow(tr("Source"), sources);
    auto *devices = new QComboBox(dialog);
    auto *baseNote = new QSpinBox(dialog);
    baseNote->setRange(0, 128 - keys.size());
    baseNote->setValue(36);
    options->addRow(tr("MIDI Input"), devices);
    options->addRow(tr("First MIDI Note"), baseNote);
    layout->addLayout(options);
    auto *status = new QLabel(dialog);
    status->setWordWrap(true);
    status->setTextFormat(Qt::PlainText);
    layout->addWidget(status);
    auto *table = new QTableWidget(0, 3, dialog);
    table->setHorizontalHeaderLabels({tr("Key"), tr("MIDI Note"), tr("Sound")});
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->verticalHeader()->hide();
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setStretchLastSection(true);
    layout->addWidget(table, 1);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
    auto *refreshDevices = buttons->addButton(tr("Refresh MIDI Inputs"), QDialogButtonBox::ActionRole);
    layout->addWidget(buttons);
    const auto currentSounds = [sources, model]() -> const QList<Sound> & {
        return sources->currentData().toBool() ? model->slices : model->files;
    };
    const auto updateRows = [sources, model, table, baseNote] {
        const auto &sounds = sources->currentData().toBool() ? model->slices : model->files;
        table->setRowCount(sounds.size());
        for (qsizetype index = 0; index < sounds.size(); ++index) {
            table->setItem(index, 0, new QTableWidgetItem(QString(keys.at(index))));
            table->setItem(index, 1, new QTableWidgetItem(QString::number(baseNote->value() + index)));
            auto *sound = new QTableWidgetItem(sounds.at(index).name);
            sound->setToolTip(sounds.at(index).path);
            table->setItem(index, 2, sound);
        }
    };
    const auto trigger = [this, currentSounds, table](int index) {
        const auto &sounds = currentSounds();
        if (index < 0 || index >= sounds.size())
            return;
        table->selectRow(index);
        const auto &sound = sounds.at(index);
        audition(sound.path, true, sound.range);
    };
    const auto refresh = [this, devices, status] {
        midi_->close();
        const QSignalBlocker block(devices);
        devices->clear();
        devices->addItem(tr("Keyboard Only"), -1);
        QString error;
        for (const auto &device : midi_->ports(error))
            devices->addItem(device.name, device.id);
        status->setText(error);
    };
    connect(devices, &QComboBox::currentIndexChanged, dialog, [this, devices, status] {
        const auto id = devices->currentData().toInt();
        QString error;
        if (id >= 0)
            midi_->open(id, error);
        else
            midi_->close();
        status->setText(error);
    });
    connect(midi_, &MidiInput::noteOn, dialog, [trigger, baseNote](int note) { trigger(note - baseNote->value()); });
    connect(midi_, &MidiInput::disconnected, dialog, [status](const QString &text) { status->setText(text); });
    connect(table, &QTableWidget::cellDoubleClicked, dialog, [trigger](int row, int) { trigger(row); });
    connect(refreshDevices, &QPushButton::clicked, dialog, refresh);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    connect(sources, &QComboBox::currentIndexChanged, dialog, updateRows);
    connect(baseNote, &QSpinBox::valueChanged, dialog, updateRows);
    // Slices can be added or moved while this window is open; keep the list in
    // step as long as it still maps the file that supplied the slices.
    connect(waveform_, &WaveformView::slicesChanged, dialog, [this, model, sources, updateRows] {
        if (resettingTimeline_ || playingPath_ != model->slicePath)
            return;
        model->slices.clear();
        const auto ranges = waveform_->sliceRanges();
        for (qsizetype index = 0; index < qMin(ranges.size(), keys.size()); ++index)
            model->slices.append({model->slicePath, tr("Slice %1").arg(index + 1), ranges.at(index)});
        if (sources->currentData().toBool())
            updateRows();
    });
    for (qsizetype index = 0; index < keys.size(); ++index) {
        auto *shortcut = new QShortcut(QKeySequence(QString(keys.at(index))), dialog);
        shortcut->setAutoRepeat(false);
        connect(shortcut, &QShortcut::activated, dialog, [trigger, index] { trigger(index); });
    }
    connect(dialog, &QDialog::finished, this, [this, dialog] {
        if (midi_)
            midi_->close();
        mappingDialog_ = nullptr;
        dialog->deleteLater();
    });
    updateRows();
    refresh();
    dialog->show();
}

void MainWindow::advancePlayback()
{
    const auto mode = preferences_.playbackMode;
    const int rows = filtered_->matchCount();
    if (mode == PlaybackMode::PlayOne || rows == 0)
        return;

    if (globalMode_) {
        const auto current = filtered_->mapFromSource(files_->indexForPath(playingPath_));
        QList<QModelIndex> playable;
        for (int row = 0; row < rows; ++row) {
            const auto candidate = filtered_->matchIndex(row);
            if (candidate.data(FileModel::offlineRole).toBool())
                continue;
            if (mode == PlaybackMode::Shuffle ? candidate != current
                : mode == PlaybackMode::RepeatList || candidate.row() > current.row())
                playable.append(candidate);
        }
        if (playable.isEmpty())
            return;
        auto next = playable.first();
        if (mode == PlaybackMode::Shuffle) {
            next = playable.at(QRandomGenerator::global()->bounded(static_cast<int>(playable.size())));
        } else {
            const auto found = std::find_if(playable.cbegin(), playable.cend(),
                [&current](const QModelIndex &candidate) { return candidate.row() > current.row(); });
            if (found != playable.cend())
                next = *found;
        }
        table_->setCurrentIndex(next);
        const auto path = selectedPath();
        if (!path.isEmpty())
            audition(path, path == playingPath_);
        return;
    }
    const auto current = filtered_->mapFromSource(files_->indexForPath(playingPath_));
    const int row = filtered_->matchOrdinal(current);
    int next = row + 1;
    if (mode == PlaybackMode::Shuffle) {
        if (rows == 1 && row == 0)
            return;
        next = QRandomGenerator::global()->bounded(rows - (row >= 0 ? 1 : 0));
        if (row >= 0 && next >= row)
            ++next;
    } else if (next == rows) {
        if (mode != PlaybackMode::RepeatList)
            return;
        next = 0;
    }
    table_->setCurrentIndex(filtered_->matchIndex(next));
    const auto path = selectedPath();
    if (!path.isEmpty())
        audition(path, path == playingPath_);
}

void MainWindow::setMuted(bool muted)
{
    if (muted_ == muted)
        return;
    muted_ = muted;
    if (muteButton_) {
        const QSignalBlocker blocked(muteButton_);
        muteButton_->setChecked(muted);
        muteButton_->setToolTip(muted ? tr("Unmute playback") : tr("Mute playback"));
        muteButton_->setAccessibleName(muted ? tr("Unmute") : tr("Mute"));
    }
    playback_->setMuted(muted);
    refreshGainLabel();
    refreshIcons();
}

void MainWindow::skipTrack(int direction)
{
    if (filtered_->matchCount() == 0)
        return;
    const auto current = filtered_->mapFromSource(files_->indexForPath(playingPath_));
    auto candidate = filtered_->adjacentMatch(current, direction > 0);
    // Offline rows stay searchable but cannot be auditioned, so step past them
    // rather than replacing the playing track with a dead one.
    while (candidate.isValid() && candidate.data(FileModel::offlineRole).toBool())
        candidate = filtered_->adjacentMatch(candidate, direction > 0);
    if (!candidate.isValid()) {
        statusBar()->showMessage(direction > 0 ? tr("This is the last track in the list.")
                                               : tr("This is the first track in the list."), 2500);
        return;
    }
    table_->setCurrentIndex(candidate);
    if (const auto path = selectedPath(); !path.isEmpty())
        audition(path, path == playingPath_);
}

void MainWindow::loadWaveform()
{
    peaks_.cancel();
    markers_.cancel();
    markers_.setFuture({});
    waveform_->setMarkers({});
    scheduleWaveformDetail();
    if (!playingPath_.isEmpty()) {
        waveform_->setLoading(tr("Analyzing waveform…"));
        setActivity(Activity::Waveform, tr("Analyzing waveform…"), -1);
        peaks_.setFuture(QtConcurrent::run(&peaksPool_, &extractPeaks, playingPath_, profile_.waveformCache()));
        if (isWavePath(playingPath_) || isAiffPath(playingPath_) || isMidiPath(playingPath_)) {
            const auto language = typography_.languageTag();
            const auto fallback = tagEncodingForFile(preferences_, playingPath_);
            markers_.setFuture(QtConcurrent::run([path = playingPath_, fallback, language] {
                if (isMidiPath(path))
                    return readMidiFile(path, fallback, language).markers;
                return isAiffPath(path) ? readAiffMetadata(path, fallback, language).markers
                                        : readWaveMarkers(path, fallback, language);
            }));
        }
    } else {
        waveform_->clearLoading();
        clearActivity(Activity::Waveform);
    }
}

void MainWindow::resetWaveformTimeline()
{
    const bool dropSliceHistory = sliceCommandsInHistory_;
    resettingTimeline_ = true;
    waveform_->resetTimeline();
    resettingTimeline_ = false;
    sliceBaseline_.clear();
    if (dropSliceHistory) {
        history_->clear();
        sliceCommandsInHistory_ = false;
    }
}

void MainWindow::applySliceHistory(const QList<FrameRange> &ranges)
{
    applyingSliceHistory_ = true;
    waveform_->setSliceRanges(ranges);
    applyingSliceHistory_ = false;
    sliceBaseline_ = waveform_->sliceRanges();
}

void MainWindow::scheduleWaveformDetail()
{
    detailTimer_->stop();
    detailPeaks_.cancel();
    detailPeaks_.setFuture({});
    if (waveform_->isVisible() && !isMinimized() && waveform_->detailRange().valid())
        detailTimer_->start();
}

void MainWindow::startClipExport(bool slices, bool chooseFolder, quint64 dragRequest)
{
    const auto source = playingPath_;
    const auto ranges = slices ? waveform_->sliceRanges() : QList<FrameRange>{waveform_->selection()};
    if (clipExportPending_ || source.isEmpty() || ranges.isEmpty() || !ranges.constFirst().valid())
        return;
    const QFileInfo file(source);
    auto folder = file.absolutePath();
    if (!slices && !dragRequest && !globalMode_ && !openingFiles_)
        folder = session_.directory;
    std::shared_ptr<QTemporaryDir> dragFolder;
    if (dragRequest) {
        dragFolder = std::make_shared<QTemporaryDir>(QDir::temp().filePath(QStringLiteral("somium-clips-XXXXXX")));
        if (!dragFolder->isValid()) {
            showStatusError(tr("Could not prepare the clip. %1").arg(dragFolder->errorString()));
            return;
        }
        folder = dragFolder->path();
    }
    if (chooseFolder) {
        folder = QFileDialog::getExistingDirectory(this, tr("Choose Clip Output Folder"), folder);
        if (folder.isEmpty())
            return;
    }
    QStringList names;
    if (slices) {
        const auto width = qMax<qsizetype>(2, QString::number(ranges.size()).size());
        for (qsizetype index = 0; index < ranges.size(); ++index)
            names.append(tr("%1 - Slice %2").arg(file.completeBaseName()).arg(index + 1, width, 10, QChar(u'0')));
    } else {
        names.append(tr("%1 - Crop").arg(file.completeBaseName()));
    }
    clipExportPending_ = true;
    clipDragFolder_ = dragFolder;
    clipDragRequest_ = dragRequest;
    statusBar()->showMessage(dragFolder ? tr("Preparing clip… Keep holding the mouse button.") : tr("Exporting audio…"));
    setActivity(Activity::ClipExport, dragFolder ? tr("Preparing clip…") : tr("Exporting audio…"), -1);
    const PitchSpeedSettings processing = exportPitchSpeed_->isChecked()
        ? PitchSpeedSettings{pitchSemitones_->value(), pitchCents_->value(), speedPercent_->value()} : PitchSpeedSettings{};
    clipExport_.setFuture(QtConcurrent::run(&exportPool_,
        [source, folder, names, ranges, preset = preferences_.clipPreset, dragFolder, processing,
         fallback = tagEncodingForFile(preferences_, source), language = typography_.languageTag()](QPromise<ClipExport> &promise) {
            exportWaveClips(promise, source, dragFolder ? dragFolder->path() : folder, names, ranges, preset, fallback,
                            language, processing);
        }));
}

void MainWindow::updateTransport()
{
    const auto filename = QFileInfo(playingPath_).fileName();
    track_->setText(filename.isEmpty() ? tr("No Track") : filename);
    track_->setToolTip(playingPath_);
    updateCanvasPlaceholder();
    timecode_->setText(QStringLiteral("%1 / %2").arg(timeText(position_), timeText(duration_)));
    waveform_->setFollowing(activePlayback_ && !pausedPlayback_);
    waveform_->setPosition(position_, duration_);
    const bool playing = activePlayback_ && !pausedPlayback_;
    // While the transport runs, a zoomed canvas pages itself to keep the
    // playhead on screen; pausing hands the view back to the user.
    playPause_->setText(playing ? tr("Pause") : tr("Play"));
    if (playPause_->property("active").toBool() != playing) {
        playPause_->setProperty("active", playing);
        playPause_->style()->unpolish(playPause_);
        playPause_->style()->polish(playPause_);
    }
    recordPlayback_->setEnabled(!recordingFinishing_);
    recordPlayback_->setText(recordingFinishing_ ? tr("Saving…")
        : recording_ ? tr("Stop Rec") : tr("Rec"));
    if (recordButton_ && recordButton_->property("active").toBool() != recording_) {
        recordButton_->setProperty("active", recording_);
        recordButton_->style()->unpolish(recordButton_);
        recordButton_->style()->polish(recordButton_);
    }
    // Playback progress arrives about fifty times a second. Rebuilding every
    // toolbar icon and the tray icon on each tick buried the GUI thread and
    // starved the playhead, so only refresh them when the visible state moves.
    if (playing != transportPlaying_ || recording_ != transportRecording_) {
        transportPlaying_ = playing;
        transportRecording_ = recording_;
        refreshIcons();
        updateTrayIcon();
    }
}

void MainWindow::updateCanvasPlaceholder()
{
    if (!visualization_ || !canvasEmpty_ || !canvasEmptyLabel_)
        return;
    if (!playingPath_.isEmpty()) {
        // A loaded track owns the slot again; the picker decides whether that
        // is the waveform or one of the spectra.
        if (visualization_->currentWidget() == canvasEmpty_) {
            const auto mode = preferences_.visualization;
            spectrum_->setMusical(mode == Visualization::MusicalSpectrum);
            visualization_->setCurrentWidget(mode == Visualization::Waveform
                ? static_cast<QWidget *>(waveform_) : static_cast<QWidget *>(spectrum_));
            updateSpectrumCapture();
        }
        return;
    }
    canvasEmptyLabel_->setText(preferences_.visualization == Visualization::Waveform
        ? tr("No audio loaded\nChoose a file to see its waveform.")
        : tr("No audio loaded\nChoose a file to see its spectrum."));
    visualization_->setCurrentWidget(canvasEmpty_);
}

void MainWindow::showStatusError(const QString &message)
{
    const auto detail = message.trimmed();
    if (detail.isEmpty() || !errorBanner_)
        return;
    // A failure outlives the status message that used to carry it: routine
    // counts, scan refreshes and timed confirmations can no longer wipe it.
    errorBanner_->showError(detail);
    // The line may still hold the operation's "working…" text; hand it back to
    // the ordinary counts instead of leaving a stale promise under the banner.
    statusBar()->clearMessage();
    updateStatus();
}

void MainWindow::clearStatusError()
{
    if (!errorBanner_ || !errorBanner_->hasError())
        return;
    errorBanner_->clearError();
    updateStatus();
}

void MainWindow::setActivity(Activity task, const QString &text, int percent)
{
    auto &state = activities_[int(task)];
    const auto progress = percent < 0 ? -1 : qBound(0, percent, 100);
    if (state.active && state.text == text && state.percent == progress)
        return;
    state = {text, progress, true};
    updateActivity();
}

void MainWindow::clearActivity(Activity task)
{
    auto &state = activities_[int(task)];
    if (!state.active)
        return;
    state = {};
    updateActivity();
}

void MainWindow::updateActivity()
{
    if (!activity_)
        return;
    for (auto &state : activities_) {
        if (!state.active)
            continue;
        const bool recording = &state == &activities_[int(Activity::Recording)];
        activity_->setTask(state.text, state.percent, recording ? tr("Stop") : QString{});
        return;
    }
    activity_->clearTask();
}

void MainWindow::setClippedState(bool clipped)
{
    clippedState_ = clipped;
    if (!clipBadge_)
        return;
    if (clipBadge_->property("clipped").toBool() != clipped) {
        clipBadge_->setProperty("clipped", clipped);
        clipBadge_->style()->unpolish(clipBadge_);
        clipBadge_->style()->polish(clipBadge_);
    }
    // The fill says clipped; the warning glyph, the weight and the tooltip say
    // it again for anyone who cannot separate the two reds.
    clipBadge_->setIcon(clipped ? uiIcon(UiIcon::Alert, iconContrastOn(theme_.tokens.meterClip), 11, true)
                                : QIcon());
    clipBadge_->setToolTip(clipped ? tr("Clipping alert (> 0 dBFS) · Click to reset peak hold")
                                   : tr("No clipping since the last reset · Click to reset peak hold"));
    clipBadge_->setAccessibleName(clipped ? tr("Clipping detected") : tr("Clip meter"));
}

void MainWindow::rebuildFacetChips()
{
    if (!facetChipsBar_ || !facetChipsLayout_)
        return;
    while (QLayoutItem *item = facetChipsLayout_->takeAt(0)) {
        if (QWidget *widget = item->widget())
            widget->deleteLater();
        delete item;
    }
    if (activeFacets_.isEmpty()) {
        facetChipsBar_->hide();
        return;
    }
    for (const auto &clause : std::as_const(activeFacets_)) {
        auto *chip = new QToolButton(facetChipsBar_);
        chip->setProperty("chip", true);
        chip->setText(facetLabelForClause(clause) + QStringLiteral("  ×"));
        chip->setToolTip(tr("Remove filter: %1").arg(clause));
        chip->setCursor(Qt::PointingHandCursor);
        connect(chip, &QToolButton::clicked, this, [this, clause] {
            activeFacets_.removeAll(clause);
            applySearchText();
        });
        facetChipsLayout_->addWidget(chip);
    }
    auto *clearAll = new QToolButton(facetChipsBar_);
    clearAll->setProperty("flatAction", true);
    clearAll->setText(tr("Clear all"));
    clearAll->setCursor(Qt::PointingHandCursor);
    connect(clearAll, &QToolButton::clicked, this, [this] {
        activeFacets_.clear();
        applySearchText();
    });
    facetChipsLayout_->addWidget(clearAll);
    facetChipsLayout_->addStretch(1);
    facetChipsBar_->show();
}

void MainWindow::refreshIcons()
{
    const auto &t = theme_.tokens;
    const QColor onPrimary = iconContrastOn(t.accentPrimary);
    const QColor onAudio = iconContrastOn(t.accentAudio);
    const QColor onClip = iconContrastOn(t.meterClip);
    const bool playing = activePlayback_ && !pausedPlayback_;

    if (playPause_)
        playPause_->setIcon(uiIcon(playing ? UiIcon::Pause : UiIcon::Play, playing ? onAudio : t.textPrimary, 14));
    if (stopButton_)
        stopButton_->setIcon(uiIcon(UiIcon::Stop, t.textSecondary, 14));
    if (previousTrack_)
        previousTrack_->setIcon(uiIcon(UiIcon::SkipPrevious, t.textSecondary, 14));
    if (nextTrack_)
        nextTrack_->setIcon(uiIcon(UiIcon::SkipNext, t.textSecondary, 14));
    if (muteButton_)
        muteButton_->setIcon(uiIcon(muted_ ? UiIcon::SpeakerMuted : UiIcon::Speaker,
                                    muted_ ? onAudio : t.textSecondary, 14));
    if (loopButton_) {
        const bool latched = loopButton_->isChecked();
        loopButton_->setIcon(uiIcon(UiIcon::Loop, latched ? onAudio : t.textSecondary, 14, latched));
    }
    if (clearRegionButton_)
        clearRegionButton_->setIcon(uiIcon(UiIcon::Close, t.textSecondary, 14));
    if (monitorButton_)
        monitorButton_->setIcon(uiIcon(UiIcon::Monitor, t.textSecondary, 14));
    if (pitchToggle_) {
        const bool latched = pitchToggle_->isChecked();
        pitchToggle_->setIcon(uiIcon(UiIcon::PitchSpeed, latched ? onPrimary : t.textSecondary, 14, latched));
    }
    if (recordPlayback_)
        recordPlayback_->setIcon(uiIcon(UiIcon::Record, recording_ ? onClip : t.meterClip, 14, recording_));
    if (clipBadge_)
        clipBadge_->setIcon(clippedState_ ? uiIcon(UiIcon::Alert, onClip, 11, true) : QIcon());
    if (visualizationPicker_) {
        visualizationPicker_->setItemIcon(0, uiIcon(UiIcon::Waveform, t.textSecondary, 14));
        visualizationPicker_->setItemIcon(1, uiIcon(UiIcon::Spectrum, t.textSecondary, 14));
        visualizationPicker_->setItemIcon(2, uiIcon(UiIcon::MusicalSpectrum, t.textSecondary, 14));
    }
    if (browseButton_)
        browseButton_->setIcon(uiIcon(UiIcon::Folder, t.textSecondary, 14));
    if (dimMatches_) {
        const bool latched = dimMatches_->isChecked();
        dimMatches_->setIcon(uiIcon(UiIcon::Dim, latched ? onPrimary : t.textSecondary, 14, latched));
    }
    if (globalSearch_) {
        const bool latched = globalSearch_->isChecked();
        globalSearch_->setIcon(uiIcon(UiIcon::Global, latched ? onPrimary : t.textSecondary, 14, latched));
    }
    if (indexRoots_)
        indexRoots_->setIcon(uiIcon(UiIcon::Folder, t.textSecondary, 14));
    if (facetButton_)
        facetButton_->setIcon(uiIcon(UiIcon::Facets, !activeFacets_.isEmpty() ? t.accentPrimary : t.textSecondary, 14, !activeFacets_.isEmpty()));
    if (favorites_)
        favorites_->setIcon(uiIcon(UiIcon::Favorites, t.textSecondary, 14));
    if (savedSearches_)
        savedSearches_->setIcon(uiIcon(UiIcon::SavedSearch, t.textSecondary, 14));
    if (scanModeButton_) {
        const auto kind = preferences_.folderScanMode == FolderScanMode::Detail ? UiIcon::ScanDetail
            : preferences_.folderScanMode == FolderScanMode::Cache ? UiIcon::ScanCache : UiIcon::ScanBullet;
        scanModeButton_->setIcon(uiIcon(kind, t.textSecondary, 14));
    }
    if (winMove_)
        winMove_->setIcon(uiIcon(UiIcon::WindowMove, t.textSecondary, 14));
    if (winMin_)
        winMin_->setIcon(uiIcon(UiIcon::WindowMin, t.textSecondary, 14));
    if (winMax_)
        winMax_->setIcon(uiIcon(isMaximized() ? UiIcon::WindowRestore : UiIcon::WindowMax, t.textSecondary, 14));
    if (winClose_)
        winClose_->setIcon(uiIcon(UiIcon::WindowClose, t.textSecondary, 14));
    if (sidebarToggle_) {
        const bool shown = sidebarToggle_->isChecked();
        sidebarToggle_->setIcon(uiIcon(UiIcon::Sidebar, shown ? t.textPrimary : t.textSecondary, 14, shown));
    }
    if (backButton_)
        backButton_->setIcon(uiIcon(UiIcon::NavigateBack, t.textSecondary, 14));
    if (forwardButton_)
        forwardButton_->setIcon(uiIcon(UiIcon::NavigateForward, t.textSecondary, 14));
    if (upButton_)
        upButton_->setIcon(uiIcon(UiIcon::NavigateUp, t.textSecondary, 14));
    if (recentButton_)
        recentButton_->setIcon(uiIcon(UiIcon::Clock, t.textSecondary, 14));
    updateNavigationState();
    for (auto *title : dockTitles_)
        title->applyTheme(t);
}

void MainWindow::applyTypography()
{
    typography_.apply(preferences_.typography);
    applyFonts();
}

void MainWindow::applyFonts()
{
    if (applyingFonts_)
        return;
    const QScopedValueRollback guard(applyingFonts_, true);
    // A styled control resolves its font from the application default, not from
    // the window it sits in, so setting only this window left every button,
    // header and tab label at the 9 pt default while the labels around them
    // grew. Install the reader's size as the application font first.
    if (qApp->font() != typography_.uiFont())
        qApp->setFont(typography_.uiFont());
    batch_->setLanguage(typography_.languageTag());
    setFont(typography_.uiFont());
    // Children that were polished while the default font was active keep that
    // face as their own (the style sheet hands it back on every polish), and an
    // inherited font cannot dislodge it. Walk the tree once and pin the reader's
    // font on each widget; the numeric faces below win over this pass.
    const auto uiFont = typography_.uiFont();
    for (auto *widget : findChildren<QWidget *>()) {
        if (widget->font() != uiFont)
            widget->setFont(uiFont);
    }
    for (auto *widget : {static_cast<QWidget *>(menuBar()), static_cast<QWidget *>(statusBar()),
                         static_cast<QWidget *>(metadata_)})
        widget->setFont(uiFont);
    if (track_) {
        QFont trackFont = typography_.uiFont();
        trackFont.setWeight(QFont::Medium);
        track_->setFont(trackFont);
    }
    if (emptyTitle_) {
        // The notice's first line is a heading, not a second sentence; one
        // weight step separates it without a second type size.
        QFont emptyFont = typography_.uiFont();
        emptyFont.setWeight(QFont::DemiBold);
        emptyTitle_->setFont(emptyFont);
    }
    timecode_->setFont(typography_.numericFont());
    format_->setFont(typography_.numericFont());
    gainLabel_->setFont(typography_.numericFont());
    gainBar_->setFont(typography_.numericFont());
    if (clipBadge_) {
        clipBadge_->setFont(typography_.numericFont());
        clipBadge_->setIconSize(QSize(metrics::scaled(11, typography_.numericFont()),
                                      metrics::scaled(11, typography_.numericFont())));
    }
    if (search_)
        search_->setFont(typography_.numericFont());
    if (outputStatus_)
        outputStatus_->setFont(typography_.numericFont());
    for (auto *label : std::as_const(loudnessNumericLabels_))
        label->setFont(typography_.numericFont());
    if (correlationMeter_)
        correlationMeter_->setFont(typography_.numericFont());
    for (auto *spin : {pitchSemitones_, pitchCents_, speedPercent_})
        spin->setFont(typography_.numericFont());
    if (playPause_)
        pinPlayPauseWidth();
    pinClipBadgeWidth();
    if (browser_)
        browser_->setHandleWidth(metrics::scaled(7, typography_.uiFont()));
    // A `font-weight` rule makes the style cache a face per widget; rebuild it
    // from the font just pinned, or the header keeps the old weight and size.
    for (auto *header : findChildren<QHeaderView *>()) {
        header->style()->unpolish(header);
        header->style()->polish(header);
    }
    const int rowHeight = typography_.rowHeight(table_->font());
    table_->verticalHeader()->setMinimumSectionSize(rowHeight);
    table_->verticalHeader()->setDefaultSectionSize(rowHeight);
    table_->viewport()->update();
    metadata_->applyTypography();
}

void MainWindow::pinPlayPauseWidth()
{
    // The transport's first button swaps between two labels that are not the
    // same width. Once the icon joins the text, "Pause" asks for more than a
    // hand-set minimum did, so the button grew while it played and pushed the
    // rest of the strip sideways on every toggle. Ask the style for both
    // labels under the current font and hold the wider call, so translations
    // and larger type settle on one width as well.
    const auto label = playPause_->text();
    int width = 0;
    for (const auto &candidate : {tr("Play"), tr("Pause")}) {
        playPause_->setText(candidate);
        width = qMax(width, playPause_->sizeHint().width());
    }
    playPause_->setText(label);
    playPause_->setFixedWidth(qMax(72, width));
}

void MainWindow::refreshGainLabel()
{
    if (!gainLabel_)
        return;
    if (muted_) {
        gainLabel_->setText(tr("Muted"));
    } else {
        const int gain = gainBar_ ? gainBar_->value() : preferences_.volumeDb;
        if (gain > 0)
            gainLabel_->setText(tr("+%1 dB").arg(gain));
        else if (gain < 0)
            gainLabel_->setText(tr("\u2212%1 dB").arg(-gain));
        else
            gainLabel_->setText(tr("0 dB"));
    }
    // "Muted" is wider than most numeric readings, and the label closes a
    // fixed-width gain block, so hold the wider box at the current type size.
    const QFontMetrics fm(gainLabel_->font());
    gainLabel_->setMinimumWidth(qMax(metrics::scaled(52, font()),
        qMax(fm.horizontalAdvance(tr("Muted")),
             fm.horizontalAdvance(tr("\u2212%1 dB").arg(60)))) + 6);
}

void MainWindow::pinClipBadgeWidth()
{
    // The badge swaps to a heavier weight while clipped. Measure both states
    // under the numeric font, then hold the wider call, so the transport does
    // not shift when the state flips and large fonts do not clip the label.
    if (!clipBadge_)
        return;
    const QFont base = clipBadge_->font();
    int width = 0;
    for (const auto weight : {QFont::Medium, QFont::Bold}) {
        QFont font = base;
        font.setWeight(weight);
        clipBadge_->setFont(font);
        width = qMax(width, clipBadge_->sizeHint().width());
    }
    clipBadge_->setFont(base);
    clipBadge_->setFixedWidth(qMax(metrics::scaled(68, base), width));
}

int MainWindow::canvasHeightLimit() const
{
    // Leave the file list room to breathe: the canvas may grow with the lane
    // count, but never past a share of the window that would push the table
    // out of view.
    return qMax(waveform_ ? waveform_->minimumCanvasHeight() : WaveformView::minCanvasHeight,
                int(height() * 0.6));
}

void MainWindow::applyCanvasHeight()
{
    if (!canvasStrip_ || !waveform_)
        return;
    const int height = qBound(waveform_->minimumCanvasHeight(), waveform_->preferredHeight(), canvasHeightLimit());
    if (canvasStrip_->height() != height)
        canvasStrip_->setFixedHeight(height);
}

void MainWindow::applyTheme()
{
    QString error;
    ThemePack theme;
    if (preferences_.themeId == QStringLiteral("system")) {
        // Follow System Colors resolves through the desktop every time, so the
        // menu entry does not have to be re-picked after a scheme change.
        const auto &appearance = systemAppearance();
        const bool dark = appearance.colorScheme == Qt::ColorScheme::Dark;
        if (appearance.highContrast) {
            theme = highContrastTheme(dark);
        } else {
            theme = loadTheme(profile_.themeDirectory(),
                              dark ? QStringLiteral("dark") : QStringLiteral("light"), error);
        }
    } else {
        theme = loadTheme(profile_.themeDirectory(), preferences_.themeId, error);
    }
    if (theme.name.isEmpty())
        theme = loadTheme(profile_.themeDirectory(), QStringLiteral("dark"), error);
    theme_ = std::move(theme);
    qApp->setPalette(theme_.palette);
    qApp->setStyleSheet(themeStyleSheet(theme_));
    applyControlStyleTokens(theme_.tokens);
    if (waveform_)
        waveform_->setTheme(theme_.tokens);
    if (spectrum_)
        spectrum_->setTheme(theme_.tokens);
    if (channelMeter_)
        channelMeter_->setTheme(theme_.tokens);
    if (gainBar_)
        gainBar_->setTheme(theme_.tokens);
    if (breadcrumb_)
        breadcrumb_->setTheme(theme_.tokens);
    if (errorBanner_) {
        // The banner keeps a white glyph set: its fill is the derived danger
        // surface, which is dark in both palettes.
        const auto ink = QColor(0xFF, 0xFF, 0xFF);
        errorBanner_->setIcons(uiIcon(UiIcon::Alert, ink), uiIcon(UiIcon::Close, ink));
    }
    if (frameOutline_)
        frameOutline_->setColor(theme_.tokens.borderFloating);
    if (search_)
        search_->setTheme(theme_.tokens);
    if (help_)
        help_->setTheme(theme_.tokens);
    if (auto *corr = static_cast<PhaseCorrelationBar *>(correlationMeter_))
        corr->setTheme(theme_.tokens);
    if (tableDelegate_) {
        tableDelegate_->setTheme(&theme_.tokens);
        if (table_)
            table_->viewport()->update();
    }
    if (folderBadges_) {
        folderBadges_->setTheme(&theme_.tokens);
        if (folderTree_)
            folderTree_->viewport()->update();
    }
    if (metadata_)
        metadata_->setTheme(theme_.tokens);
    refreshIcons();
    updateTrayIcon();
    // A new sheet re-polishes widgets and drops explicit fonts, so lay the
    // typography back on top once the whole tree has seen the new sheet.
    if (batch_)
        applyFonts();
}

void MainWindow::applyMotion()
{
    // Only the two continuous animations the canvas and the meter own are
    // governed here. The desktop effects are already off for every profile;
    // turning them back on for "Full" would not restore anything inside the
    // window, so the setting does not pretend to.
    if (channelMeter_)
        channelMeter_->setMotionReduced(motionReduced(preferences_.motion));
}

void MainWindow::setFolderSidebarVisible(bool visible)
{
    const bool changed = preferences_.foldersSidebarVisible != visible;
    preferences_.foldersSidebarVisible = visible;
    // With the sidebar gone the splitter hands its whole width to the table;
    // the remembered sizes are untouched and apply again on the way back.
    if (navigation_)
        navigation_->setVisible(visible);
    if (sidebarToggle_) {
        {
            const QSignalBlocker blocked(sidebarToggle_);
            sidebarToggle_->setChecked(visible);
        }
        // The glyph carries the state (rail filled, brighter ink) instead of a
        // lit background, and the baked colour has to follow the toggle here
        // because only a theme change otherwise repaints the strip.
        sidebarToggle_->setIcon(uiIcon(UiIcon::Sidebar,
            visible ? theme_.tokens.textPrimary : theme_.tokens.textSecondary, 14, visible));
        sidebarToggle_->setToolTip(visible ? tr("Hide the folder sidebar  (Ctrl+B)")
                                           : tr("Show the folder sidebar  (Ctrl+B)"));
    }
    if (foldersSidebarAction_ && foldersSidebarAction_->isChecked() != visible) {
        const QSignalBlocker blocked(foldersSidebarAction_);
        foldersSidebarAction_->setChecked(visible);
    }
    if (changed && !profile_.savePreferences(preferences_))
        showStatusError(tr("Could not save preferences."));
}

void MainWindow::setBorderlessWindow(bool enabled)
{
    if (enabled && !windowControls_) {
        windowControls_ = new QWidget(menuBar());
        auto *layout = new QHBoxLayout(windowControls_);
        layout->setContentsMargins(4, 0, 2, 0);
        layout->setSpacing(2);
        winMove_ = new QToolButton(windowControls_);
        winMove_->setProperty("flatAction", true);
        winMove_->setAccessibleName(tr("Move Window"));
        winMove_->setToolTip(tr("Drag to move window"));
        connect(winMove_, &QToolButton::pressed, this, [this] {
            if (auto *handle = windowHandle())
                handle->startSystemMove();
        });
        layout->addWidget(winMove_);
        const auto control = [this, layout](const QString &label, const auto &action) {
            auto *button = new QToolButton(windowControls_);
            button->setProperty("flatAction", true);
            button->setAccessibleName(label);
            button->setToolTip(label);
            connect(button, &QToolButton::clicked, this, action);
            layout->addWidget(button);
            return button;
        };
        winMin_ = control(tr("Minimize"), [this] { showMinimized(); });
        winMax_ = control(tr("Maximize or Restore"), [this] {
            isMaximized() ? showNormal() : showMaximized();
            refreshIcons();
        });
        winClose_ = control(tr("Close"), [this] { close(); });
        menuBar()->setCornerWidget(windowControls_);
        refreshIcons();
    }
    if (windowControls_)
        windowControls_->setVisible(enabled);
    frameless_ = enabled;
    if (!frameOutline_)
        frameOutline_ = new FramelessOutline(this);
    frameOutline_->setColor(theme_.tokens.borderFloating);
    if (!resizeBorder_)
        resizeBorder_ = std::make_unique<WindowResizeBorder>(this);
    // The strip above the content is the window's own title bar here, so its
    // blank area drags the window and a double press toggles maximize.
    if (menuBar())
        menuBar()->installEventFilter(this);
    const bool visible = isVisible();
    const auto state = windowState();
    setWindowFlag(Qt::FramelessWindowHint, enabled);
    if (visible) {
        setWindowState(state);
        show();
    }
    updateFramelessOverlays();
}

void MainWindow::updateFramelessOverlays()
{
    if (frameOutline_) {
        frameOutline_->setVisible(frameless_ && isVisible());
        if (frameOutline_->isVisible()) {
            frameOutline_->setGeometry(rect());
            frameOutline_->raise();
        }
    }
    if (resizeBorder_)
        resizeBorder_->setActive(frameless_);
}

void MainWindow::showThemeMenu(QMenu &menu)
{
    menu.clear();
    const auto directory = profile_.themeDirectory();
    const auto activate = [this](const QString &id) {
        preferences_.themeId = id;
        applyTheme();
        if (!profile_.savePreferences(preferences_))
            showStatusError(tr("Could not save the selected theme."));
    };
    auto *system = menu.addAction(tr("Follow System Colors"), this,
        [activate] { activate(QStringLiteral("system")); });
    system->setCheckable(true);
    system->setChecked(preferences_.themeId == QStringLiteral("system"));
    system->setToolTip(tr("Use the desktop's light or dark direction, and its high-contrast preference"));
    menu.addSeparator();
    for (const auto &id : availableThemes(directory)) {
        QString error;
        const auto theme = loadTheme(directory, id, error);
        if (theme.name.isEmpty())
            continue;
        auto *action = menu.addAction(theme.name, this, [activate, id] { activate(id); });
        action->setCheckable(true);
        action->setChecked(preferences_.themeId == id);
    }
    menu.addSeparator();
    menu.addAction(tr("Import Theme Pack…"), this, [this, directory, activate] {
        const auto path = QFileDialog::getOpenFileName(this, tr("Import Theme Pack"), {}, tr("JSON theme packs (*.json)"));
        if (path.isEmpty())
            return;
        QString error;
        const auto id = importTheme(directory, path, error);
        if (id.isEmpty())
            QMessageBox::warning(this, tr("Import Theme Pack"), error);
        else
            activate(id);
    });
}

void MainWindow::bindShortcut(const QString &id, QAction *action, const QList<QKeySequence> &defaults)
{
    const auto &binding = shortcutBindings_.emplaceBack(id, QString(action->text()).remove(u'&'), defaults);
    shortcutActions_.append(action);
    action->setShortcuts(shortcutKeys(binding, preferences_.shortcuts));
}

void MainWindow::showPreferences(PreferencesPage page)
{
    // Apply keeps the dialog open; Save closes it. Both call the same path, so
    // a setting applied from the dialog lands exactly where its menu item
    // would have put it; the second call after Apply only sees differences and
    // leaves the index and the audio output alone.
    auto updated = editPreferences(this, preferences_, session_.directory, shortcutBindings_, page,
                                   [this](const Preferences &candidate) { return applyPreferences(candidate); });
    if (updated)
        applyPreferences(*updated);
}

bool MainWindow::applyPreferences(const Preferences &candidate)
{
    Preferences next = candidate;
    const bool changedRecallShortcut = next.recallShortcut != preferences_.recallShortcut;
    if (changedRecallShortcut && !applyRecallShortcut(next.recallShortcut)) {
        applyRecallShortcut(preferences_.recallShortcut);
        QMessageBox::warning(this, tr("Global Recall Shortcut"),
            tr("The desktop could not register this shortcut. Choose a different key combination."));
        return false;
    }
    if (!profile_.savePreferences(next)) {
        if (next.recallShortcut != preferences_.recallShortcut)
            applyRecallShortcut(preferences_.recallShortcut);
        showStatusError(tr("Could not save preferences."));
        return false;
    }

    const Preferences previous = preferences_;
    const bool changedEncoding = next.tagEncoding != previous.tagEncoding
        || next.folderEncodings != previous.folderEncodings
        || next.typography.cjkLanguage != previous.typography.cjkLanguage;
    const bool changedSoundFont = next.midiSoundFont != previous.midiSoundFont;
    preferences_ = std::move(next);
    playback_->setOutputSettings(preferences_.audioOutput);
    if (changedSoundFont) {
        setMidiSoundFontPath(preferences_.midiSoundFont);
        if (isMidiPath(playingPath_)) {
            stopPlayback();
            waveformReady_ = false;
            waveform_->setPeaks({});
            waveform_->setDetailPeaks({});
            snappedPoints_.cancel();
            if (clipDragFolder_)
                clipExport_.cancel();
            loadWaveform();
        }
    }
    for (qsizetype index = 0; index < shortcutBindings_.size(); ++index)
        shortcutActions_.at(index)->setShortcuts(shortcutKeys(shortcutBindings_.at(index), preferences_.shortcuts));
    applyTypography();
    if (preferences_.motion != previous.motion)
        applyMotion();
    if (preferences_.themeId != previous.themeId)
        applyTheme();
    if (preferences_.language != previous.language) {
        installTranslator(*qApp, preferences_.language);
        // The menus and docks were built with the previous catalogue and are
        // not rebuilt in place, so say plainly what is and is not relabelled.
        statusBar()->showMessage(tr("Interface language saved. Restart Somium to relabel the main window."), 6000);
    }
    updateMetadata();
    if (changedEncoding && (openingFiles_ || preferences_.folderScanMode != FolderScanMode::Cache)) {
        searchMetadata_.cancel();
        searchMetadata_.setFuture({});
        filtered_->setSearchMetadata({});
        inspectFilterMetadata();
        updateStatus();
    }
    if ((changedEncoding || (changedSoundFont && preferences_.indexAcoustics))
        && indexQueried_ && !preferences_.indexRoots.isEmpty())
        rebuildIndex();

    // Settings that own a widget or a worker rather than only a menu check.
    if (preferences_.borderlessWindow != previous.borderlessWindow)
        setBorderlessWindow(preferences_.borderlessWindow);
    if (preferences_.separateWaveformChannels != previous.separateWaveformChannels)
        waveform_->setSeparateChannels(preferences_.separateWaveformChannels);
    if (preferences_.foldersSidebarVisible != previous.foldersSidebarVisible)
        setFolderSidebarVisible(preferences_.foldersSidebarVisible);
    if (preferences_.keepInTray != previous.keepInTray)
        syncTray();
    if (preferences_.waveformSnap != previous.waveformSnap) {
        waveform_->setSnap(preferences_.waveformSnap);
        snappedPoints_.cancel();
    }
    throttleScans_->store(preferences_.throttleScans, std::memory_order_relaxed);
    if (preferences_.folderScanMode != previous.folderScanMode && scanModeMenu_) {
        // The status-bar menu and its button label are the other half of this
        // setting; without them the dialog would change the scan behaviour while
        // the corner still named the old mode.
        for (auto *action : scanModeMenu_->actions()) {
            if (action->isSeparator() || action->data().isNull())
                continue;
            const bool active = action->data().toInt() == static_cast<int>(preferences_.folderScanMode);
            const QSignalBlocker blocked(action);
            action->setChecked(active);
            if (active && scanModeButton_)
                scanModeButton_->setText(action->text());
        }
        updateScanModeTooltip();
    }
    if (preferences_.folderScanMode != previous.folderScanMode && !openingFiles_) {
        refreshIcons();
        if (!globalMode_)
            filtered_->setSearchMetadata({});
        else
            savedFolder_.metadata.clear();
        browseFolder();
    }
    syncPreferenceActions();
    return true;
}

void MainWindow::syncPreferenceActions()
{
    // The menus stay authoritative for one-click toggles; after the dialog
    // writes the same fields these items must show where they now stand. The
    // blocker keeps the toggled handlers from writing the settings back.
    const auto sync = [](QAction *action, bool checked) {
        if (!action || action->isChecked() == checked)
            return;
        const QSignalBlocker blocked(action);
        action->setChecked(checked);
    };
    sync(borderlessAction_, preferences_.borderlessWindow);
    sync(splitChannelsAction_, preferences_.separateWaveformChannels);
    sync(trayAction_, preferences_.keepInTray);
    sync(escapeHidesAction_, preferences_.escapeHides);
    sync(doubleClickAction_, preferences_.doubleClickAuditions);
    sync(keepPositionAction_, preferences_.keepPlaybackPosition);
    sync(throttleScansAction_, preferences_.throttleScans);
    const auto syncChoice = [](const QList<QAction *> &actions, int value) {
        for (auto *action : actions) {
            const QSignalBlocker blocked(action);
            action->setChecked(action->data().toInt() == value);
        }
    };
    syncChoice(playbackModeActions_, static_cast<int>(preferences_.playbackMode));
    syncChoice(snapActions_, static_cast<int>(preferences_.waveformSnap));
}

void MainWindow::updateMetadata()
{
    const auto current = filtered_->mapToSource(table_->currentIndex());
    const auto *file = metadata_->isVisible() && current.isValid() ? &files_->files().at(current.row()) : nullptr;
    const auto encoding = file ? tagEncodingForFile(preferences_, file->path) : preferences_.tagEncoding;
    QStringList tags;
    QList<MetadataField> cached;
    if (file && current.row() < files_->metadata().size()) {
        const auto &metadata = files_->metadata().at(current.row());
        if (file->offline || (!globalMode_ && preferences_.folderScanMode == FolderScanMode::Cache
            && !metadata.cachedFields.isEmpty())) {
            cached = metadata.cachedFields;
            tags = metadata.inferredTags;
        } else if (metadata.acoustics) {
            tags = acousticKeywords(*metadata.acoustics);
        }
    }
    metadata_->inspect(file, encoding, typography_.languageTag(), std::move(tags), cached);
}

void MainWindow::configureTray()
{
    updateTrayIcon();
    tray_->setToolTip(QApplication::applicationName());
    auto *menu = new QMenu(this);
    menu->addAction(tr("Show Somium"), this, [this] { showForRecall(); });
    menu->addAction(tr("Quit Completely"), qApp, &QCoreApplication::quit);
    tray_->setContextMenu(menu);
    connect(tray_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger)
            toggleVisibility();
        else if (reason == QSystemTrayIcon::MiddleClick)
            togglePlayback();
    });
    connect(trayPoll_, &QTimer::timeout, this, &MainWindow::syncTray);
    trayPoll_->setInterval(1000);
}

void MainWindow::syncTray()
{
    const bool usable = preferences_.keepInTray && QSystemTrayIcon::isSystemTrayAvailable();
    if (tray_->isVisible() != usable)
        tray_->setVisible(usable);
    if (leavingViaTray_ && !usable)
        showForRecall();
    if (preferences_.keepInTray && !trayPoll_->isActive())
        trayPoll_->start();
    else if (!preferences_.keepInTray)
        trayPoll_->stop();
}

void MainWindow::updateTrayIcon()
{
    if (!tray_)
        return;
    const bool playing = activePlayback_ && !pausedPlayback_;
    const bool scanning = scan_.isRunning() || searchMetadata_.isRunning() || indexUpdating_;
    const auto state = playing ? TrayIconState::Playing
        : scanning ? TrayIconState::Scanning : TrayIconState::Idle;
    tray_->setIcon(trayIcon(state, theme_.tokens.dark));
}

void MainWindow::start(bool silent)
{
    // The tag database keys on plain paths, so a profile that moved between
    // platforms through Path Aliases needs the same rewrite the session and
    // preferences already get on load. Do it before the first scan reads tags.
    if (!preferences_.pathAliases.isEmpty()) {
        const auto aliases = preferences_.pathAliases;
        QString error;
        const auto moved = remapUserTagPaths(profile_.userTagDatabase(),
            [aliases](const QString &path) { return mapPortablePath(path, aliases); }, error);
        if (!error.isEmpty())
            showStatusError(tr("User tags could not follow the moved profile. %1").arg(error));
        else if (moved > 0)
            trace(QStringLiteral("tags.paths_migrated"), moved);
    }
    syncTray();
    if (QFileInfo::exists(profile_.metadataJournal()))
        QTimer::singleShot(0, this, &MainWindow::recoverEmbeddedMetadata);
    if (GlobalShortcut::supported() && !preferences_.recallShortcut.isEmpty()) {
        QTimer::singleShot(0, this, [this] {
            if (!applyRecallShortcut(preferences_.recallShortcut)) {
                statusBar()->showMessage(tr("Could not register the global recall shortcut."), 10000);
                trace(QStringLiteral("recall.shortcut_registration_failed"));
            }
        });
    }
    if (silent && tray_->isVisible()) {
        leavingViaTray_ = true;
        return;
    }
    show();
}

bool MainWindow::applyRecallShortcut(const QString &shortcut)
{
    const auto key = QKeySequence::fromString(shortcut, QKeySequence::PortableText);
    if (!shortcut.isEmpty() && key.isEmpty())
        return false;
    return globalShortcut_.activate(key, [this](const QString &token) {
        trace(QStringLiteral("recall.shortcut_activated"));
        toggleVisibility(token);
    }, [this] {
        statusBar()->showMessage(tr("Global recall is unavailable. Bind Somium --toggle in the desktop keyboard settings."), 15000);
        trace(QStringLiteral("recall.shortcut_registration_failed"));
    });
}

void MainWindow::refreshAfterStartup()
{
    folderModel_->setRootPath(QDir::rootPath());
    restoreFolderTree();
    // Opening a file at launch already starts the listing for its folder;
    // scanning again on the first paint would only duplicate that work.
    if (!openingFiles_ && !scan_.isRunning() && !folderListingReady_)
        browseFolder();
}

void MainWindow::showForRecall(const QString &activationToken)
{
    leavingViaTray_ = false;
    measuringRecall_ = measuringRecall_ || !isVisible() || isMinimized();
    const auto oldToken = activationToken.isEmpty() ? QByteArray{} : qgetenv("XDG_ACTIVATION_TOKEN");
    if (!activationToken.isEmpty())
        qputenv("XDG_ACTIVATION_TOKEN", activationToken.toUtf8());
    if (isMinimized())
        setWindowState(windowState() & ~Qt::WindowMinimized);
    show();
    raise();
    activateWindow();
    if (!activationToken.isEmpty()) {
        if (oldToken.isNull())
            qunsetenv("XDG_ACTIVATION_TOKEN");
        else
            qputenv("XDG_ACTIVATION_TOKEN", oldToken);
    }
    search_->setFocus(Qt::ShortcutFocusReason);
    if (measuringRecall_ && !waveformReady_ && !playingPath_.isEmpty())
        QTimer::singleShot(0, this, [this] {
            if (isVisible() && !waveformReady_)
                loadWaveform();
        });
}

void MainWindow::toggleVisibility(const QString &activationToken)
{
    if (isVisible() && !isMinimized() && tray_->isVisible() && QSystemTrayIcon::isSystemTrayAvailable())
        hideToTray();
    else
        showForRecall(activationToken);
}

void MainWindow::hideToTray()
{
    persistSession();
    leavingViaTray_ = true;
    peaks_.cancel();
    peaks_.setFuture({});
    markers_.cancel();
    markers_.setFuture({});
    waveform_->setMarkers({});
    waveform_->setPeaks({});
    waveform_->setDetailPeaks({});
    waveform_->clearLoading();
    clearActivity(Activity::Waveform);
    snappedPoints_.cancel();
    if (clipDragFolder_)
        clipExport_.cancel();
    waveformReady_ = false;
    playback_->releaseIdle();
    hide();
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (tray_->isVisible() && QSystemTrayIcon::isSystemTrayAvailable()) {
        // With residency on, close hides the window instead of ending it. The
        // first close is the only surprising one: say where the window went
        // once, then trust the tray to be the everyday behaviour.
        if (!preferences_.trayHintShown) {
            preferences_.trayHintShown = true;
            if (!profile_.savePreferences(preferences_))
                showStatusError(tr("Could not save preferences."));
            if (QSystemTrayIcon::supportsMessages()) {
                tray_->showMessage(tr("Somium is still running"),
                    tr("Closing the window keeps Somium in the tray. Click the tray icon to "
                       "reopen it, or use Quit Completely to exit."),
                    QSystemTrayIcon::Information, 6000);
            } else {
                statusBar()->showMessage(tr("Somium is still running in the tray."), 6000);
            }
        }
        event->ignore();
        hideToTray();
        return;
    }
    QMainWindow::closeEvent(event);
}

void MainWindow::paintEvent(QPaintEvent *event)
{
    QMainWindow::paintEvent(event);
    if (firstPaint_) {
        firstPaint_ = false;
        QTimer::singleShot(0, this, [this] {
            trace(QStringLiteral("startup.cached_view_ready"), files_->rowCount());
            emit cachedViewReady();
            if (!playingPath_.isEmpty() && !waveformReady_ && !peaks_.isRunning())
                loadWaveform();
        });
    }
    if (measuringRecall_) {
        measuringRecall_ = false;
        QTimer::singleShot(0, this, [] { trace(QStringLiteral("recall.paint_ready")); });
    }
}

bool MainWindow::cachedViewUsable() const
{
    return isVisible() && focusWidget() == search_ && files_->rowCount() > 0
        && selectedPath() == session_.selectedPath;
}

void MainWindow::openFiles(const QStringList &paths)
{
    if (paths.isEmpty())
        return;
    globalSearch_->setChecked(false);
    if (!openingFiles_) {
        session_.selectedPath = selectedPath();
        session_.cachedRows = files_->files();
    }
    scan_.cancel();
    rescanFolderMetadata_ = false;
    folderListingReady_ = false;
    folderCacheMissing_ = false;
    folderMetadataRefreshPending_ = false;
    selectedMetadata_.cancel();
    openingFiles_ = true;
    directoryUnavailable_ = false;
    QList<AudioFile> opened;
    for (const auto &path : paths)
        opened.append({QDir::fromNativeSeparators(path), -1, 0});
    const auto firstPath = opened.constFirst().path;
    const bool audio = isAudioExtension(QFileInfo(firstPath).suffix());
    files_->setFiles(std::move(opened));
    search_->clear();
    restoreSelection(firstPath);
    updateStatus();
    trace(QStringLiteral("window.files_opened"), files_->rowCount());
    showForRecall();

    // Opening a file is a playback request: start that file instead of
    // leaving the previous track's waveform and playhead on screen. The
    // restart drops the position to the beginning of the new file.
    if (audio)
        audition(firstPath, true);

    // Opening a file makes its folder the working folder: a refresh has to
    // list the siblings so nearby tracks are one click away, instead of
    // jumping back to whatever folder was on screen before. The single file
    // stays on screen until the listing arrives, then applyListing() puts the
    // selection back on the file that is playing.
    if (audio) {
        const auto folder = QFileInfo(firstPath).absolutePath();
        if (!folder.isEmpty()) {
            const bool moved = folder != session_.directory;
            session_.directory = folder;
            if (moved)
                recordDirectoryVisit(folder);
            noteRecentFolder(folder);
            syncPathStrip();
            restoreFolderTree();
            openingFiles_ = false;
            refresh();
        }
    }
}

void MainWindow::switchDirectory(const QString &directory)
{
    globalSearch_->setChecked(false);
    const auto absolute = QDir::cleanPath(directory);
    const auto previous = session_.directory;
    if (absolute != session_.directory || openingFiles_) {
        rescanFolderMetadata_ = false;
        selectedMetadata_.cancel();
        session_.directory = absolute;
        session_.selectedPath.clear();
        files_->setFiles({});
        search_->clear();
    }
    openingFiles_ = false;
    if (absolute != previous)
        recordDirectoryVisit(absolute);
    noteRecentFolder(absolute);
    syncPathStrip();
    restoreFolderTree();
    browseFolder();
}

void MainWindow::recordDirectoryVisit(const QString &path)
{
    if (path.isEmpty() || navigatingHistory_)
        return;
    if (directoryHistoryIndex_ >= 0 && directoryHistory_.value(directoryHistoryIndex_) == path)
        return;
    // A fresh visit after a step back discards the forward branch, exactly like
    // a browser tab.
    while (directoryHistory_.size() > directoryHistoryIndex_ + 1)
        directoryHistory_.removeLast();
    constexpr int maxHistory = 100;
    if (directoryHistory_.size() >= maxHistory)
        directoryHistory_.removeFirst();
    directoryHistory_.append(path);
    directoryHistoryIndex_ = directoryHistory_.size() - 1;
    updateNavigationState();
}

void MainWindow::noteRecentFolder(const QString &path)
{
    if (path.isEmpty())
        return;
    session_.recentFolders.removeAll(path);
    session_.recentFolders.prepend(path);
    constexpr int maxRecent = 12;
    while (session_.recentFolders.size() > maxRecent)
        session_.recentFolders.removeLast();
    updateNavigationState();
}

void MainWindow::syncPathStrip()
{
    if (directory_ && directory_->text() != session_.directory)
        directory_->setText(session_.directory);
    if (breadcrumb_)
        breadcrumb_->setPath(session_.directory);
    updateNavigationState();
}

void MainWindow::updateNavigationState()
{
    const bool canBack = directoryHistoryIndex_ > 0;
    const bool canForward = directoryHistoryIndex_ >= 0
        && directoryHistoryIndex_ + 1 < directoryHistory_.size();
    QDir parent(session_.directory);
    const bool canUp = !session_.directory.isEmpty() && parent.cdUp();
    if (backButton_)
        backButton_->setEnabled(canBack);
    if (forwardButton_)
        forwardButton_->setEnabled(canForward);
    if (upButton_)
        upButton_->setEnabled(canUp);
    if (recentButton_)
        recentButton_->setEnabled(!session_.recentFolders.isEmpty());
    if (backAction_)
        backAction_->setEnabled(canBack);
    if (forwardAction_)
        forwardAction_->setEnabled(canForward);
    if (upAction_)
        upAction_->setEnabled(canUp);
}

void MainWindow::navigateBack()
{
    if (directoryHistoryIndex_ <= 0)
        return;
    --directoryHistoryIndex_;
    const QScopedValueRollback guard(navigatingHistory_, true);
    switchDirectory(directoryHistory_.at(directoryHistoryIndex_));
}

void MainWindow::navigateForward()
{
    if (directoryHistoryIndex_ + 1 >= directoryHistory_.size())
        return;
    ++directoryHistoryIndex_;
    const QScopedValueRollback guard(navigatingHistory_, true);
    switchDirectory(directoryHistory_.at(directoryHistoryIndex_));
}

void MainWindow::navigateUp()
{
    QDir parent(session_.directory);
    if (!parent.cdUp())
        return;
    switchDirectory(parent.absolutePath());
}

void MainWindow::showRecentFolders()
{
    QMenu menu(this);
    int shown = 0;
    for (const auto &path : std::as_const(session_.recentFolders)) {
        if (path == session_.directory)
            continue;
        auto label = QDir::toNativeSeparators(path);
        label.replace(u'&', QStringLiteral("&&"));
        menu.addAction(label, this, [this, path] { switchDirectory(path); });
        ++shown;
    }
    if (shown == 0)
        menu.addAction(tr("No other folders yet"))->setEnabled(false);
    menu.addSeparator();
    auto *clear = menu.addAction(tr("Clear Recent Folders"), this, [this] {
        session_.recentFolders.clear();
        updateNavigationState();
    });
    clear->setEnabled(shown > 0);
    if (!recentButton_)
        return;
    menu.exec(recentButton_->mapToGlobal(QPoint(0, recentButton_->height())));
}

void MainWindow::restoreFolderTree()
{
    QModelIndex waitParent;
    const auto item = folderIndexForPath(session_.directory, &waitParent);
    if (!item.isValid()) {
        folderTreePathLoading_ = true;
        folderTreeWaitParent_ = waitParent;
        return;
    }
    folderTreePathLoading_ = false;
    // A freshly started tree shows nothing but the collapsed root, so the
    // folder restored from the session would stay hidden while the path strip
    // names it. Expand the branch down to that folder; expanding only sets view
    // state and the model fills each level as it loads. A folder that is
    // already current is left alone, so a branch the user closed stays closed.
    if (folderTree_->currentIndex() == item)
        return;
    for (QModelIndex branch = item.parent(); branch.isValid(); branch = branch.parent()) {
        if (!folderTree_->isExpanded(branch))
            folderTree_->setExpanded(branch, true);
    }
    folderTree_->setCurrentIndex(item);
    folderTree_->scrollTo(item, QAbstractItemView::EnsureVisible);
    // Every level that was still loading now inserts its rows above the folder
    // and pushes it back out of view, so scroll again once they settle.
    folderTreeRevealPending_ = true;
    scheduleFolderTreeReveal();
}

void MainWindow::scheduleFolderTreeReveal()
{
    // Restarted by every insert, so the scroll waits for the branch to stop
    // growing instead of running once per loaded level.
    const auto generation = ++folderTreeRevealGeneration_;
    QTimer::singleShot(150, this, [this, generation] {
        if (generation != folderTreeRevealGeneration_ || !folderTreeRevealPending_)
            return;
        folderTreeRevealPending_ = false;
        const auto item = folderTree_->currentIndex();
        if (item.isValid())
            folderTree_->scrollTo(item, QAbstractItemView::EnsureVisible);
    });
}

// QFileSystemModel::index(const QString &) builds the path nodes itself and
// mangles drive-qualified paths ("D:/Music" becomes "D://Music"); the shell
// lookup behind the folder icon rejects that form, so those rows stay blank.
// Walk the rows the model already listed instead, fetching one level at a time.
QModelIndex MainWindow::folderIndexForPath(const QString &path, QModelIndex *waitParent)
{
    *waitParent = {};
    const auto cleaned = QDir::cleanPath(path);
    if (cleaned.isEmpty())
        return {};

    const auto normalized = [](QString value) {
        value = QDir::cleanPath(value);
        while (value.size() > 1 && value.endsWith(u'/'))
            value.chop(1);
        return value;
    };

    // Rows are matched from the top down, so build the path each row should
    // report. The model lists a root row first: "/" on POSIX, "D:" for a
    // drive, and one "//server/share" row for a UNC share.
    QStringList steps;
    const auto parts = cleaned.split(u'/', Qt::SkipEmptyParts);
    if (cleaned.startsWith(u"//")) {
        if (parts.size() < 2)
            return {};
        auto share = QStringLiteral("//") + parts.at(0) + u'/' + parts.at(1);
        steps.append(share);
        for (qsizetype index = 2; index < parts.size(); ++index) {
            share += u'/' + parts.at(index);
            steps.append(share);
        }
    } else {
        QString prefix = cleaned.startsWith(u'/') ? QStringLiteral("/") : QString();
        if (!prefix.isEmpty())
            steps.append(prefix);
        for (const auto &part : parts) {
            if (!prefix.isEmpty() && !prefix.endsWith(u'/'))
                prefix += u'/';
            prefix += part;
            steps.append(prefix);
        }
    }

    QModelIndex parent;
    for (const auto &step : steps) {
        const auto wanted = normalized(step);

        QModelIndex match;
        const int rows = folderModel_->rowCount(parent);
        for (int row = 0; row < rows; ++row) {
            const auto candidate = folderModel_->index(row, 0, parent);
            if (QString::compare(normalized(folderModel_->filePath(candidate)), wanted,
                                 Qt::CaseInsensitive) == 0) {
                match = candidate;
                break;
            }
        }
        if (!match.isValid()) {
            if (folderModel_->canFetchMore(parent))
                folderModel_->fetchMore(parent);
            *waitParent = parent;
            return {};
        }
        parent = match;
    }
    return parent;
}

void MainWindow::refresh()
{
    refreshFolder(false);
}

void MainWindow::browseFolder()
{
    rescanFolderMetadata_ = false;
    refreshFolder(preferences_.folderScanMode == FolderScanMode::Cache);
}

void MainWindow::refreshFolder(bool cacheOnly)
{
    if (openingFiles_) {
        openingFiles_ = false;
        if (globalMode_) {
            savedFolder_.files = session_.cachedRows;
            savedFolder_.searchRows.clear();
            savedFolderSelection_ = session_.selectedPath;
        } else {
            files_->setFiles(std::move(session_.cachedRows));
            restoreSelection(session_.selectedPath);
        }
    }
    scan_.cancel();
    searchMetadata_.cancel();
    searchMetadata_.setFuture({});
    folderListingReady_ = false;
    folderListed_ = false;
    folderCacheMissing_ = false;
    folderMetadataRefreshPending_ = false;
    directoryUnavailable_ = false;
    if (!globalMode_)
        statusBar()->showMessage(scansPaused_ ? tr("Background scans paused")
            : cacheOnly ? tr("Reading folder cache…") : tr("Reading folder…"));
    if (cacheOnly) {
        scan_.setFuture(QtConcurrent::run(&scanPool_, &loadFolderListing, profile_.folderCache(), session_.directory,
                                          session_.recursive, ScanThrottle{throttleScans_}));
    } else {
        scan_.setFuture(QtConcurrent::run(&scanPool_, &listDirectory, session_.directory, session_.recursive,
                                          ScanThrottle{throttleScans_}));
    }
    if (scansPaused_)
        scan_.suspend();
    updateTrayIcon();
}

void MainWindow::applyListing()
{
    const auto future = scan_.future();
    if (!future.isFinished() || future.isCanceled() || future.resultCount() == 0 || openingFiles_)
        return;

    auto result = future.result();
    const auto subdirectories = result.subdirectories;
    directoryUnavailable_ = result.unavailable;
    folderCacheMissing_ = result.fromCache && !result.cacheHit;
    folderListingReady_ = !result.fromCache && !result.unavailable;
    // A cache hit and a finished scan both answer "what is in this folder";
    // only a miss or an unavailable path leaves the notice still waiting.
    folderListed_ = !result.unavailable && !folderCacheMissing_;
    const bool rescan = std::exchange(rescanFolderMetadata_, false);
    const bool refreshCache = folderListingReady_ && preferences_.folderScanMode == FolderScanMode::Cache;
    if (folderListingReady_ && rescan && !preferences_.indexRoots.isEmpty()) {
        for (const auto &file : std::as_const(result.files))
            forceIndexMetadata_.insert(file.path);
        indexChanges_->start();
    }
    if (globalMode_) {
        watchBrowsedFolder({});
        folderMetadataRefreshPending_ = refreshCache;
        if (!result.unavailable && !folderCacheMissing_)
            savedFolder_ = std::move(result);
        return;
    }
    if (!result.unavailable && !folderCacheMissing_) {
        const auto selected = selectedPath();
        files_->setFiles(std::move(result.files), std::move(result.searchRows));
        if (result.fromCache)
            filtered_->setSearchMetadata(std::move(result.metadata));
        else
            inspectFilterMetadata(rescan, refreshCache);
        restoreSelection(selected);
        persistSession();
    }
    watchBrowsedFolder(folderListed_ ? subdirectories : QStringList{});
    updateStatus();
    updateTrayIcon();
    trace(QStringLiteral("library.scan_finished"), files_->rowCount());
}

void MainWindow::inspectFilterMetadata(bool force, bool refreshCache)
{
    if (globalMode_ || searchMetadata_.isRunning() || (!force && !files_->metadata().isEmpty()))
        return;
    if (openingFiles_) {
        bool technicalColumns = false;
        for (int column = FileModel::Duration; column < FileModel::ColumnCount; ++column)
            technicalColumns = technicalColumns || !table_->isColumnHidden(column);
        if (files_->rowCount() == 0 || (!technicalColumns && !filtered_->needsMetadata()))
            return;
        searchMetadata_.setFuture(QtConcurrent::run(&searchPool_, &inspectDirectory, files_->files(),
            preferences_, typography_.languageTag(), profile_.userTagDatabase(), ScanThrottle{throttleScans_}));
        if (scansPaused_)
            searchMetadata_.suspend();
        return;
    }
    if (!folderListingReady_ || (!force && !refreshCache && preferences_.folderScanMode != FolderScanMode::Detail))
        return;
    if (files_->rowCount() == 0)
        folderListingReady_ = false;
    searchMetadata_.setFuture(QtConcurrent::run(&searchPool_, &cacheFolderMetadata, profile_.folderCache(),
        session_.directory, session_.recursive, files_->files(), preferences_, typography_.languageTag(),
        profile_.userTagDatabase(), force, ScanThrottle{throttleScans_}));
    if (scansPaused_)
        searchMetadata_.suspend();
}

void MainWindow::refreshSelectedMetadata()
{
    auto selected = selectedFiles();
    selected.removeIf([](const AudioFile &file) { return file.offline; });
    if (selected.isEmpty())
        return;
    selectedMetadata_.cancel();
    selectedMetadata_.setFuture({});
    metadataRefreshFiles_ = selected;
    selectedMetadata_.setFuture(QtConcurrent::run(&scanPool_, &inspectDirectory, std::move(selected), preferences_,
        typography_.languageTag(), profile_.userTagDatabase(), ScanThrottle{}));
    statusBar()->showMessage(tr("Reading selected metadata…"));
}

void MainWindow::showFavorites()
{
    QMenu menu(favorites_);
    const bool saved = isFolderIn(preferences_.favoriteFolders, session_.directory);
    menu.addAction(saved ? tr("Remove Current Folder from Favorites") : tr("Add Current Folder to Favorites"), this,
                   [this, saved] { setFolderFavorite(session_.directory, !saved); });
    if (!preferences_.favoriteFolders.isEmpty())
        menu.addSeparator();
    for (const auto &path : std::as_const(preferences_.favoriteFolders)) {
        auto label = path;
        label.replace(u'&', QStringLiteral("&&"));
        menu.addAction(label, this, [this, path] { switchDirectory(path); });
    }
    menu.exec(favorites_->mapToGlobal(QPoint(0, favorites_->height())));
}

void MainWindow::applySearchText()
{
    QString error;
    auto input = search_->text().trimmed();
    if (!activeFacets_.isEmpty()) {
        if (!input.isEmpty())
            input = u'(' + input + u')' + u' ';
        std::array<QStringList, 5> categories;
        for (const auto &facet : std::as_const(activeFacets_))
            categories[facetCategory(facet)].append(facet);
        QStringList clauses;
        for (const auto &category : categories) {
            if (category.size() > 1)
                clauses.append(u'(' + category.join(QStringLiteral(" | ")) + u')');
            else if (!category.isEmpty())
                clauses.append(category.first());
        }
        input += clauses.join(u' ');
    }
    auto query = Query::parse(input, error);
    searchError_->setText(error);
    searchError_->setVisible(!error.isEmpty());
    facetButton_->setText(activeFacets_.isEmpty() ? tr("Facets") : tr("Facets (%1)").arg(activeFacets_.size()));
    rebuildFacetChips();
    refreshIcons();
    if (!query)
        return;
    if (globalMode_) {
        globalQuery_ = std::move(*query);
        indexOffset_ = 0;
        requestIndexPage();
    } else {
        filtered_->setQuery(std::move(*query));
        inspectFilterMetadata();
        updateStatus();
    }
}

void MainWindow::insertSearchSample(const QString &sample)
{
    auto text = search_->text();
    auto from = search_->hasSelectedText() ? search_->selectionStart() : search_->cursorPosition();
    const auto length = search_->hasSelectedText() ? static_cast<int>(search_->selectedText().size()) : 0;
    from = qBound(0, from, static_cast<int>(text.size()));
    text.replace(from, qMin(length, static_cast<int>(text.size()) - from), sample);
    search_->setText(text);
    search_->setFocus(Qt::OtherFocusReason);
    // A sample that carries a value selects it, so the next keystroke replaces
    // the placeholder instead of appending to it; a bare qualifier leaves the
    // caret ready for the value.
    const auto open = static_cast<int>(sample.indexOf(u'"'));
    const auto close = open >= 0 ? static_cast<int>(sample.indexOf(u'"', open + 1)) : -1;
    if (close > open + 1)
        search_->setSelection(from + open + 1, close - open - 1);
    else
        search_->setCursorPosition(from + static_cast<int>(sample.size()));
}

void MainWindow::showHelp(HelpDialog::Page page)
{
    if (!help_) {
        help_ = new HelpDialog(theme_.tokens, this);
        help_->setAttribute(Qt::WA_DeleteOnClose);
    }
    // The key page is rebuilt on every open - not only when it is the page
    // being asked for - so switching to its tab by hand never shows an empty
    // list. Resolving and laying out a few dozen rows costs nothing.
    help_->setShortcuts(shortcutGroups());
    help_->showPage(page);
}

QString MainWindow::shortcutGroupTitle(const QAction *action) const
{
    const auto objects = action->associatedObjects();
    for (auto *object : objects) {
        auto *menu = qobject_cast<QMenu *>(object);
        if (!menu)
            continue;
        // A submenu's own title is too fine a division to read under; the
        // heading it hangs off is the one a reader scans for.
        const auto *top = menu;
        while (auto *parent = qobject_cast<QMenu *>(top->parentWidget()))
            top = parent;
        auto title = top->title();
        title.remove(u'&');
        if (!title.isEmpty())
            return title;
    }
    for (auto *object : objects) {
        if (qobject_cast<QAbstractItemView *>(object))
            return tr("File table");
    }
    return tr("Window");
}

QList<HelpDialog::ShortcutGroup> MainWindow::shortcutGroups() const
{
    QList<HelpDialog::ShortcutGroup> groups;
    QHash<QString, qsizetype> positions;
    for (qsizetype index = 0; index < shortcutBindings_.size() && index < shortcutActions_.size(); ++index) {
        const auto &binding = shortcutBindings_.at(index);
        QStringList chords;
        for (const auto &key : shortcutKeys(binding, preferences_.shortcuts)) {
            const auto text = key.toString(QKeySequence::NativeText);
            if (!text.isEmpty())
                chords.append(text);
        }
        // A command left without a key is not a shortcut; the preferences
        // editor is where it waits to get one back.
        if (chords.isEmpty())
            continue;

        const auto title = shortcutGroupTitle(shortcutActions_.at(index));
        if (!positions.contains(title)) {
            positions.insert(title, groups.size());
            groups.append(HelpDialog::ShortcutGroup{title, {}});
        }
        groups[positions.value(title)].entries.append(
            HelpDialog::ShortcutEntry{chords.join(tr(" or ")), binding.label});
    }

    // The bindings are registered in build order, which is not the order a
    // reader knows: walk the menu bar first and keep the commands that live
    // outside it - the table's own, the window's - at the end.
    QStringList menus;
    for (auto *action : menuBar()->actions()) {
        if (auto *menu = action->menu()) {
            auto title = menu->title();
            title.remove(u'&');
            menus.append(title);
        }
    }
    const auto rank = [&menus](const QString &title) {
        const auto index = menus.indexOf(title);
        return index < 0 ? qsizetype(menus.size()) : qsizetype(index);
    };
    std::stable_sort(groups.begin(), groups.end(),
        [&rank](const HelpDialog::ShortcutGroup &left, const HelpDialog::ShortcutGroup &right) {
            return rank(left.title) < rank(right.title);
        });
    return groups;
}

void MainWindow::showAbout()
{
    if (!about_) {
        AboutInfo info;
        info.settingsPath = profile_.identity();
        info.cachePath = profile_.cacheDirectory();
        info.portable = !profile_.usesSystemPaths();
        about_ = new AboutDialog(info, this);
        about_->setAttribute(Qt::WA_DeleteOnClose);
    }
    about_->show();
    about_->raise();
    about_->activateWindow();
}

void MainWindow::showDiagnostics()
{
    if (!diagnostics_) {
        diagnostics_ = new DiagnosticsDialog(
            [this] { return diagnosticsReport(); },
            [this] { resetLibraryIndex(); },
            [this] { clearCaches(); }, profile_.identity(), this);
        diagnostics_->setAttribute(Qt::WA_DeleteOnClose);
    }
    diagnostics_->show();
    diagnostics_->raise();
    diagnostics_->activateWindow();
}

QString MainWindow::diagnosticsReport() const
{
    QString text;
    QTextStream out(&text);
    const auto &appearance = systemAppearance();
    out << "Somium " << QCoreApplication::applicationVersion();
#ifdef SOMIUM_BUILD_TYPE
    out << " (" << SOMIUM_BUILD_TYPE << ")";
#endif
    out << '\n';
    out << "Qt " << qVersion() << " · " << QSysInfo::prettyProductName() << " ("
        << QSysInfo::currentCpuArchitecture() << ") · " << QGuiApplication::platformName() << '\n';
    out << "Interface " << interfaceLocale() << " · profile language " << preferences_.language << '\n';
    out << "Theme " << preferences_.themeId << " · desktop scheme "
        << (appearance.colorScheme == Qt::ColorScheme::Dark ? "dark"
            : appearance.colorScheme == Qt::ColorScheme::Light ? "light" : "unknown")
        << " · high contrast " << (appearance.highContrast ? "on" : "off") << " · motion "
        << (motionReduced(preferences_.motion) ? "reduced" : "full") << '\n';
    out << "Settings " << profile_.identity() << '\n';
    out << "Cache " << profile_.cacheDirectory() << '\n';
    const QFileInfo index(profile_.libraryIndex());
    out << "Library index " << (index.exists() ? QString::number(index.size() / 1024.0, 'f', 1) + " KiB"
                                             : QStringLiteral("not built"))
        << " · " << preferences_.indexRoots.size() << " root(s) · global "
        << (globalMode_ ? "on" : "off") << '\n';
    out << "Folder " << session_.directory << " · " << filtered_->rowCount() << " row(s)";
    if (!search_->text().trimmed().isEmpty())
        out << " · filter " << search_->text().trimmed();
    out << '\n';
    return text;
}

void MainWindow::resetLibraryIndex()
{
    const auto answer = QMessageBox::warning(this, tr("Reset Library Index"),
        tr("Delete the search index and rebuild it from the index folders? Metadata cached for folders that are "
           "offline will be lost."),
        QMessageBox::Reset | QMessageBox::Cancel, QMessageBox::Cancel);
    if (answer != QMessageBox::Reset)
        return;
    indexState_.cancel();
    if (!indexState_.isFinished())
        indexState_.waitForFinished();
    QStringList failed;
    for (const auto &path : {profile_.libraryIndex(), profile_.libraryIndex() + QStringLiteral("-wal"),
                             profile_.libraryIndex() + QStringLiteral("-shm")}) {
        if (QFileInfo::exists(path) && !QFile::remove(path))
            failed.append(QFileInfo(path).fileName());
    }
    if (!failed.isEmpty()) {
        showStatusError(tr("Could not delete %1. Close other Somium windows and try again.")
                            .arg(failed.join(QStringLiteral(", "))));
        return;
    }
    rebuildIndex();
    statusBar()->showMessage(tr("Library index reset. Rebuilding in the background."), 6000);
}

void MainWindow::clearCaches()
{
    const auto answer = QMessageBox::warning(this, tr("Clear Caches"),
        tr("Delete the waveform and folder-listing caches? They are rebuilt as you browse; the index, tags and "
           "preferences are kept."),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (answer != QMessageBox::Yes)
        return;
    QStringList failed;
    QDir waveforms(profile_.waveformCache());
    if (waveforms.exists() && !waveforms.removeRecursively())
        failed.append(QFileInfo(profile_.waveformCache()).fileName());
    for (const auto &path : {profile_.folderCache(), profile_.folderCache() + QStringLiteral("-wal"),
                             profile_.folderCache() + QStringLiteral("-shm")}) {
        if (QFileInfo::exists(path) && !QFile::remove(path))
            failed.append(QFileInfo(path).fileName());
    }
    if (!failed.isEmpty()) {
        showStatusError(tr("Could not delete %1.").arg(failed.join(QStringLiteral(", "))));
        return;
    }
    statusBar()->showMessage(tr("Caches cleared."), 4000);
}

void MainWindow::updateScanModeTooltip()
{
    if (!scanModeButton_)
        return;
    // The button can only show the mode's name, so the tooltip carries the
    // sentence that says what the active mode reads.
    scanModeButton_->setToolTip(tr("Folder scan mode · %1\n%2")
        .arg(scanModeName(preferences_.folderScanMode), scanModeSummary(preferences_.folderScanMode)));
}

void MainWindow::showFacets()
{
    QMenu menu(facetButton_);
    for (const auto &[label, expression] : facetDefinitions) {
        const auto clause = QString::fromLatin1(expression);
        auto *action = menu.addAction(QCoreApplication::translate("MainWindow", label));
        action->setCheckable(true);
        action->setChecked(activeFacets_.contains(clause));
        connect(action, &QAction::toggled, this, [this, clause](bool enabled) {
            if (enabled)
                activeFacets_.append(clause);
            else
                activeFacets_.removeAll(clause);
            applySearchText();
        });
    }
    if (!activeFacets_.isEmpty()) {
        menu.addSeparator();
        menu.addAction(tr("Clear Facets"), this, [this] {
            activeFacets_.clear();
            applySearchText();
        });
    }
    menu.exec(facetButton_->mapToGlobal(QPoint(0, facetButton_->height())));
}

void MainWindow::showSavedSearches()
{
    QMenu menu(savedSearches_);
    menu.addAction(tr("Save Current Search…"), this, [this] {
        bool accepted = false;
        const auto name = QInputDialog::getText(this, tr("Save Search"), tr("Name"), QLineEdit::Normal,
            search_->text().simplified().left(100), &accepted).trimmed().left(200);
        if (!accepted || name.isEmpty())
            return;
        const auto *header = table_->horizontalHeader();
        const SavedSearch search{name, search_->text().left(8192), activeFacets_, globalMode_,
            header->sortIndicatorSection(), header->sortIndicatorOrder() == Qt::DescendingOrder};
        auto &saved = preferences_.savedSearches;
        const auto entry = std::find_if(saved.begin(), saved.end(), [&name](const SavedSearch &record) {
            return record.name == name;
        });
        if (entry != saved.end()) {
            const auto answer = QMessageBox::question(this, tr("Replace Saved Search"),
                tr("A saved search named “%1” already exists. Replace it? You can undo this with Edit → Undo.").arg(name),
                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
            if (answer == QMessageBox::Yes)
                rewriteSavedSearch(int(entry - saved.begin()), search, tr("Replace Saved Search"));
        } else if (saved.size() < 500) {
            addSavedSearch(search);
        }
    });
    if (!preferences_.savedSearches.isEmpty()) {
        menu.addSeparator();
        auto *remove = menu.addMenu(tr("Remove Saved Search"));
        for (int index = 0; index < preferences_.savedSearches.size(); ++index) {
            const auto search = preferences_.savedSearches.at(index);
            menu.addAction(search.name, this, [this, search] {
                globalSearch_->setChecked(search.global);
                activeFacets_ = search.facets;
                const QSignalBlocker block(search_);
                search_->setText(search.query);
                applySearchText();
                if (search.sortColumn >= -1 && search.sortColumn < FileModel::ColumnCount)
                    table_->sortByColumn(search.sortColumn, search.descending ? Qt::DescendingOrder : Qt::AscendingOrder);
            });
            auto *action = remove->addAction(search.name, this, [this, index = index, name = search.name] {
                const auto answer = QMessageBox::question(this, tr("Remove Saved Search"),
                    tr("Remove the saved search “%1”? You can undo this with Edit → Undo.").arg(name),
                    QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
                if (answer == QMessageBox::Yes)
                    removeSavedSearch(index);
            });
            action->setToolTip(tr("Remove “%1”").arg(search.name));
        }
    }
    menu.exec(savedSearches_->mapToGlobal(QPoint(0, savedSearches_->height())));
}

void MainWindow::persistSavedSearches()
{
    if (!profile_.savePreferences(preferences_))
        showStatusError(tr("Could not save the saved searches."));
}

void MainWindow::addSavedSearch(const SavedSearch &search)
{
    history_->push(new CallbackCommand(tr("Save Search"),
        [this, name = search.name] {
            preferences_.savedSearches.removeIf([&name](const SavedSearch &entry) { return entry.name == name; });
            persistSavedSearches();
        },
        [this, search] {
            auto &saved = preferences_.savedSearches;
            const auto entry = std::find_if(saved.begin(), saved.end(), [&search](const SavedSearch &record) {
                return record.name == search.name;
            });
            if (entry == saved.end())
                saved.append(search);
            else
                *entry = search;
            persistSavedSearches();
        }));
}

void MainWindow::rewriteSavedSearch(int index, const SavedSearch &search, const QString &text)
{
    const auto previous = preferences_.savedSearches.value(index);
    const auto apply = [this, index](const SavedSearch &record) {
        auto &saved = preferences_.savedSearches;
        const auto entry = std::find_if(saved.begin(), saved.end(), [&record](const SavedSearch &candidate) {
            return candidate.name == record.name;
        });
        if (entry != saved.end())
            *entry = record;
        else
            saved.insert(qMin(index, int(saved.size())), record);
        persistSavedSearches();
    };
    history_->push(new CallbackCommand(text,
        [apply, previous] { apply(previous); },
        [apply, search] { apply(search); }));
}

void MainWindow::removeSavedSearch(int index)
{
    const auto record = preferences_.savedSearches.value(index);
    if (record.name.isEmpty())
        return;
    history_->push(new CallbackCommand(tr("Remove Saved Search"),
        [this, index, record] {
            auto &saved = preferences_.savedSearches;
            saved.insert(qMin(index, int(saved.size())), record);
            persistSavedSearches();
        },
        [this, name = record.name] {
            preferences_.savedSearches.removeIf([&name](const SavedSearch &entry) { return entry.name == name; });
            persistSavedSearches();
        }));
}

void MainWindow::setGlobalSearch(bool enabled)
{
    if (globalMode_ == enabled)
        return;
    if (!enabled) {
        similarSound_.clear();
        clearSimilarity_->hide();
    }
    searchMetadata_.cancel();
    searchMetadata_.setFuture({});
    indexResults_.cancel();
    indexResults_.setFuture({});
    globalMode_ = enabled;
    dimMatches_->setVisible(!enabled);
    indexRoots_->setVisible(enabled);
    previousPage_->hide();
    nextPage_->hide();
    pageStatus_->hide();
    pageTotal_ = 0;
    searchError_->hide();
    search_->setPlaceholderText(enabled
        ? tr("Search indexed folders  (e.g. desc:metal hz:>=96000)")
        : tr("Filter files  (e.g. desc:metal hz:>=96000 -snow)"));
    search_->setAccessibleName(search_->placeholderText());
    {
        const QSignalBlocker block(search_);
        if (enabled) {
            folderQueryText_ = search_->text();
            search_->setText(globalQueryText_);
        } else {
            globalQueryText_ = search_->text();
            search_->setText(folderQueryText_);
        }
    }
    if (enabled) {
        folderColumns_ = table_->horizontalHeader()->saveState();
        table_->setColumnHidden(FileModel::Parent, false);
        table_->setColumnHidden(FileModel::Path, false);
        table_->sortByColumn(-1, Qt::AscendingOrder);
        savedFolder_.files = files_->files();
        savedFolder_.searchRows = files_->searchRows();
        savedFolder_.metadata = files_->metadata();
        savedFolderSelection_ = selectedPath();
        filtered_->setQuery({});
        filtered_->setDimmed(false);
        files_->setFiles({});
        if (!indexQueried_ && !preferences_.indexRoots.isEmpty())
            rebuildIndex();
        applySearchText();
    } else {
        table_->horizontalHeader()->restoreState(folderColumns_);
        filtered_->setDimmed(preferences_.dimNonmatches);
        files_->setFiles(std::move(savedFolder_.files), std::move(savedFolder_.searchRows));
        filtered_->setSearchMetadata(std::move(savedFolder_.metadata));
        inspectFilterMetadata(false, std::exchange(folderMetadataRefreshPending_, false));
        applySearchText();
        restoreSelection(savedFolderSelection_);
    }
    search_->setFocus();
}

void MainWindow::updateFolderMarkers()
{
    if (folderBadges_)
        folderBadges_->setMarkedFolders(preferences_.indexRoots, preferences_.favoriteFolders);
    if (folderTree_)
        folderTree_->viewport()->update();
}

void MainWindow::setFolderIndexed(const QString &path, bool indexed)
{
    const auto clean = QDir::cleanPath(path);
    if (clean.isEmpty() || isFolderIn(preferences_.indexRoots, clean) == indexed)
        return;
    if (indexed) {
        preferences_.indexRoots.append(clean);
    } else {
        removeFolder(preferences_.indexRoots, clean);
        for (auto entry = preferences_.indexVolumeLocations.begin();
             entry != preferences_.indexVolumeLocations.end();) {
            if (QDir::cleanPath(entry.key()) == clean)
                entry = preferences_.indexVolumeLocations.erase(entry);
            else
                ++entry;
        }
    }
    if (!profile_.savePreferences(preferences_)) {
        showStatusError(tr("Could not save index folders."));
        return;
    }
    updateFolderMarkers();
    indexOffset_ = 0;
    if (!indexed && globalMode_)
        files_->setFiles({});
    rebuildIndex();
    // The empty notice offers the add command only while the index has no
    // roots; adding one here has to retract it without waiting for the next
    // scan or search to refresh the status line.
    updateEmptyState();
    statusBar()->showMessage(indexed ? tr("Indexing %1").arg(QDir::toNativeSeparators(clean))
                                     : tr("Removed %1 from the index").arg(QDir::toNativeSeparators(clean)),
                             4000);
}

void MainWindow::setFolderFavorite(const QString &path, bool favorite)
{
    const auto clean = QDir::cleanPath(path);
    if (clean.isEmpty() || isFolderIn(preferences_.favoriteFolders, clean) == favorite)
        return;
    if (favorite)
        preferences_.favoriteFolders.append(clean);
    else
        removeFolder(preferences_.favoriteFolders, clean);
    if (!profile_.savePreferences(preferences_)) {
        showStatusError(tr("Could not save favorite folders."));
        return;
    }
    updateFolderMarkers();
    statusBar()->showMessage(favorite
        ? tr("Added %1 to Favorites").arg(QDir::toNativeSeparators(clean))
        : tr("Removed %1 from Favorites").arg(QDir::toNativeSeparators(clean)), 4000);
}

void MainWindow::showIndexRoots(const QPoint &position)
{
    // Roots are added and removed from the folder tree's context menu, next to
    // the folder they belong to; this menu reports the current set and keeps
    // the index-wide switches. The first profile has no tree entry to right-
    // click yet, so the same add lives here as an enabled command.
    QMenu menu(indexRoots_);
    if (preferences_.indexRoots.isEmpty()) {
        auto *none = menu.addAction(tr("No indexed folders yet"));
        none->setEnabled(false);
        auto *lead = menu.addAction(tr("Indexed folders are what Global search reads."));
        lead->setEnabled(false);
    } else {
        auto *count = menu.addAction(tr("%n index folder(s)", nullptr,
                                        static_cast<int>(preferences_.indexRoots.size())));
        count->setEnabled(false);
    }
    menu.addAction(tr("Add Index Folder…"), this, [this] {
        const auto start = session_.directory.isEmpty() ? QDir::homePath() : session_.directory;
        const auto path = QFileDialog::getExistingDirectory(this, tr("Add Index Folder"), start);
        if (!path.isEmpty())
            setFolderIndexed(path, true);
    });
    if (!preferences_.indexRoots.isEmpty()) {
        auto *hint = menu.addAction(tr("Add or remove index folders from the folder tree"));
        hint->setEnabled(false);
    }
    menu.addSeparator();
    if (!preferences_.indexRoots.isEmpty()) {
        auto *acoustics = menu.addAction(tr("Analyze Acoustics for Similarity Search"));
        acoustics->setCheckable(true);
        acoustics->setChecked(preferences_.indexAcoustics);
        acoustics->setToolTip(tr("Stores acoustic features during indexing, which adds bright, dark and "
                                 "percussive tags and enables Find Similar Sounds."));
        connect(acoustics, &QAction::toggled, this, [this](bool enabled) {
            preferences_.indexAcoustics = enabled;
            profile_.savePreferences(preferences_);
            if (!enabled) {
                similarSound_.clear();
                clearSimilarity_->hide();
            }
            rebuildIndex();
        });
        menu.addAction(tr("Refresh Index"), this, &MainWindow::rebuildIndex);
        menu.addAction(tr("What Similarity Search Needs…"), this,
            [this] { showHelp(HelpDialog::Page::Search); });
    }
    menu.setToolTipsVisible(true);
    menu.exec(indexRoots_->mapToGlobal(position));
}

void MainWindow::rebuildIndex()
{
    if (indexUpdating_) {
        indexDirty_ = true;
        return;
    }
    indexQueried_ = true;
    indexState_.cancel();
    indexUpdating_ = true;
    indexError_.clear();
    if (preferences_.indexRoots.isEmpty() || scansPaused_) {
        clearActivity(Activity::Index);
    } else {
        setActivity(Activity::Index, preferences_.indexAcoustics
            ? tr("Updating search index · analyzing audio…") : tr("Updating search index…"), -1);
    }
    indexState_.setFuture(QtConcurrent::run(&indexPool_, &updateLibraryIndex, profile_.libraryIndex(),
        preferences_.indexRoots, preferences_, typography_.languageTag(), profile_.userTagDatabase(),
        std::exchange(forceIndexMetadata_, {}), std::function<LibraryVolumes()>{mountedLibraryVolumes},
        ScanThrottle{throttleScans_}));
    if (scansPaused_)
        indexState_.suspend();
    if (globalMode_)
        updateStatus();
    updateTrayIcon();
}

void MainWindow::watchIndexPaths()
{
    auto candidates = currentIndexState_.watchedPaths;
    const QSet<QString> needed(candidates.cbegin(), candidates.cend());
    const auto existing = indexWatcher_->directories() + indexWatcher_->files();
    const QSet<QString> known(existing.cbegin(), existing.cend());
    QStringList obsolete;
    for (const auto &path : existing) {
        if (!needed.contains(path))
            obsolete.append(path);
    }
    if (!obsolete.isEmpty())
        indexWatcher_->removePaths(obsolete);
    candidates.removeIf([&known](const QString &path) { return known.contains(path); });
    if (!candidates.isEmpty() && !indexWatcher_->addPaths(candidates).isEmpty())
        currentIndexState_.coverageLimited = true;
    if (currentIndexState_.coverageLimited || !currentIndexState_.offlineRoots.isEmpty())
        indexReconcile_->start();
    else
        indexReconcile_->stop();
    if (currentIndexState_.tracksVolumes && !indexVolumePoll_->isActive())
        indexVolumePoll_->start();
    else if (!currentIndexState_.tracksVolumes)
        indexVolumePoll_->stop();
}

void MainWindow::watchBrowsedFolder(const QStringList &subdirectories)
{
    // The folder view answers from its own watcher rather than the index, so an
    // unindexed folder notices files another application adds or rewrites. A
    // recursive view also watches the subfolders it lists, up to a small budget;
    // anything deeper needs the index or a manual refresh.
    constexpr int watchBudget = 512;
    QStringList wanted;
    if (!globalMode_ && !scansPaused_ && !session_.directory.isEmpty()) {
        wanted.append(session_.directory);
        for (const auto &path : subdirectories) {
            if (wanted.size() >= watchBudget)
                break;
            wanted.append(path);
        }
    }
    const auto existing = folderWatcher_->directories() + folderWatcher_->files();
    const QSet<QString> needed(wanted.cbegin(), wanted.cend());
    const QSet<QString> known(existing.cbegin(), existing.cend());
    QStringList obsolete;
    for (const auto &path : existing) {
        if (!needed.contains(path))
            obsolete.append(path);
    }
    if (!obsolete.isEmpty())
        folderWatcher_->removePaths(obsolete);
    wanted.removeIf([&known](const QString &path) { return known.contains(path); });
    // A refused watch is not fatal: the folder still refreshes on F5, and the
    // index watcher covers the same paths when they are indexed.
    if (!wanted.isEmpty())
        folderWatcher_->addPaths(wanted);
}

void MainWindow::requestIndexPage()
{
    indexResults_.cancel();
    indexResults_.setFuture({});
    indexError_.clear();
    if (preferences_.indexRoots.isEmpty()) {
        files_->setFiles({});
        previousPage_->hide();
        nextPage_->hide();
        pageStatus_->hide();
        pageTotal_ = 0;
        updateStatus();
        return;
    }
    indexResults_.setFuture(QtConcurrent::run(&indexSearchPool_, &searchLibraryIndex, profile_.libraryIndex(),
        globalQuery_, indexPageSize, indexOffset_, similarSound_));
    previousPage_->setEnabled(false);
    nextPage_->setEnabled(false);
    updateStatus();
}

void MainWindow::applyIndexPage()
{
    const auto future = indexResults_.future();
    if (!globalMode_ || !future.isFinished() || future.isCanceled() || future.resultCount() == 0)
        return;
    const auto result = future.result();
    indexError_ = result.error;
    if (result.error.isEmpty()) {
        const auto selected = selectedPath();
        files_->setFiles(result.files);
        filtered_->setSearchMetadata(result.metadata);
        restoreSelection(selected);
        updateMetadata();
        previousPage_->setVisible(indexOffset_ > 0);
        previousPage_->setEnabled(indexOffset_ > 0);
        nextPage_->setVisible(result.hasMore || indexOffset_ > 0);
        nextPage_->setEnabled(result.hasMore);
        pageTotal_ = result.total;
        const qint64 rows = files_->rowCount();
        // Only a result set that actually spans pages needs the readout; a
        // single folder-sized page keeps the bar uncluttered.
        const bool paged = pageTotal_ > indexPageSize || indexOffset_ > 0;
        pageStatus_->setVisible(paged && rows > 0);
        if (paged && rows > 0) {
            const auto first = QLocale().toString(indexOffset_ + 1);
            const auto last = QLocale().toString(indexOffset_ + rows);
            const auto total = QLocale().toString(pageTotal_);
            pageStatus_->setText(tr("%1–%2 of %3").arg(first, last, total));
            const qint64 page = indexOffset_ / indexPageSize + 1;
            const qint64 pages = (pageTotal_ + indexPageSize - 1) / indexPageSize;
            pageStatus_->setToolTip(tr("Page %1 of %2").arg(QLocale().toString(page), QLocale().toString(pages)));
        }
        trace(QStringLiteral("index.page_ready"), files_->rowCount());
    }
    updateStatus();
}

QList<AudioFile> MainWindow::selectedFiles() const
{
    auto rows = table_->selectionModel()->selectedRows();
    std::sort(rows.begin(), rows.end(), [](const auto &left, const auto &right) { return left.row() < right.row(); });
    QList<AudioFile> selection;
    selection.reserve(rows.size());
    for (const auto &row : rows) {
        const auto source = filtered_->mapToSource(row);
        if (source.isValid())
            selection.append(files_->files().at(source.row()));
    }
    return selection;
}

void MainWindow::showFileMenu(const QPoint &position)
{
    const auto item = table_->indexAt(position);
    const auto source = filtered_->mapToSource(item);
    if (!source.isValid())
        return;
    const auto file = files_->files().at(source.row());
    if (QApplication::keyboardModifiers().testFlag(Qt::ShiftModifier)) {
        if (!file.offline)
            showInFileManager(file.path, this);
        return;
    }
    if (!table_->selectionModel()->isSelected(item))
        table_->setCurrentIndex(item);

    const auto selection = selectedFiles();
    const auto cell = item.data().toString();
    QMenu menu(table_);
    menu.setToolTipsVisible(true);
    menu.addAction(tr("Copy This Cell Value"), this, [cell] { QApplication::clipboard()->setText(cell); });
    auto *single = menu.addMenu(tr("Copy Metadata"));
    for (const auto format : {MetadataFormat::Text, MetadataFormat::Json, MetadataFormat::Markdown, MetadataFormat::Summary}) {
        single->addAction(metadataFormatName(format), this, [this, file, format] {
            startMetadataExport({file}, format, MetadataScope::FullFile, false);
        });
    }
    // One level below the file menu, not two: the scope is spelled out in each
    // label instead of hidden behind another submenu, so a copy format is one
    // click from the menu that opens it.
    const auto addBatchOptions = [this, &selection](QMenu *submenu, bool toFile) {
        submenu->setEnabled(!selection.isEmpty());
        const auto add = [&](const QString &label, MetadataFormat format, MetadataScope scope) {
            submenu->addAction(label, this, [this, &selection, format, scope, toFile] {
                startMetadataExport(selection, format, scope, toFile);
            });
        };
        for (const auto format : {MetadataFormat::Tsv, MetadataFormat::Csv, MetadataFormat::Json, MetadataFormat::Markdown})
            add(tr("%1 · Visible Columns").arg(metadataFormatName(format)), format, MetadataScope::VisibleColumns);
        submenu->addSeparator();
        for (const auto format : {MetadataFormat::Tsv, MetadataFormat::Csv, MetadataFormat::Json, MetadataFormat::Markdown})
            add(tr("%1 · Technical Fields").arg(metadataFormatName(format)), format, MetadataScope::Technical);
        submenu->addSeparator();
        for (const auto format : {MetadataFormat::Paths, MetadataFormat::Names})
            add(metadataFormatName(format), format, MetadataScope::VisibleColumns);
        if (!preferences_.metadataExportPresets.isEmpty()) {
            submenu->addSeparator();
            for (const auto &preset : preferences_.metadataExportPresets) {
                auto title = tr("Preset · %1").arg(preset.name);
                title.replace(u'&', QStringLiteral("&&"));
                submenu->addAction(title, this, [this, &selection, preset, toFile] {
                    startPresetMetadataExport(selection, preset, toFile);
                });
            }
        }
    };
    addBatchOptions(menu.addMenu(tr("Batch Copy Metadata")), false);
    addBatchOptions(menu.addMenu(tr("Export Metadata…")), true);
    QStringList editPaths;
    QStringList tagPaths;
    for (const auto &selected : selection) {
        tagPaths.append(selected.path);
        if (!selected.offline)
            editPaths.append(selected.path);
    }
    auto *tags = menu.addAction(tr("Edit User Tags…"), this, [this, tagPaths] { editUserTags(tagPaths); });
    tags->setEnabled(!tagPaths.isEmpty());
    // The row command is offered whether or not the index is ready: the help it
    // needs is a single confirmation, and hiding it kept the feature invisible.
    auto *similar = menu.addAction(tr("Find Similar Sounds"), this,
        [this, path = file.path] { ensureSimilarityReady(path); });
    similar->setToolTip(tr("Searches the index for sounds whose acoustic features are close to this file"));
    auto *edit = menu.addAction(tr("Edit Embedded Metadata…"), this, [this, editPaths] {
        editEmbeddedMetadata(editPaths);
    });
    const bool allOnline = editPaths.size() == selection.size() && !editPaths.isEmpty();
    const bool anyWritable = std::any_of(editPaths.cbegin(), editPaths.cend(), [](const QString &path) {
        return tagWriteFormat(path) != TagFormat::Unsupported;
    });
    const bool allWritable = allOnline && std::all_of(editPaths.cbegin(), editPaths.cend(), [](const QString &path) {
        return tagWriteFormat(path) != TagFormat::Unsupported;
    });
    edit->setEnabled(anyWritable);
    if (!allOnline)
        edit->setToolTip(tr("Some selected files are offline; only files that are present can be edited."));
    else if (!allWritable)
        edit->setToolTip(tr("Each writable format is edited on its own tab; other files are skipped."));
    else
        edit->setToolTip(tr("Edit one field across the selection."));
    auto *verify = menu.addAction(tr("Verify Embedded Metadata…"), this, [this, editPaths] {
        startMetadataOperation(tr("Verifying embedded metadata…"), editPaths.size(),
            [editPaths](const TagWriteCallbacks &callbacks) { return verifyEmbeddedTags(editPaths, callbacks); });
    });
    verify->setEnabled(allWritable);
    if (!allWritable)
        verify->setToolTip(tr("Verification requires files whose format can store embedded tags."));
    auto *headers = menu.addAction(tr("Include Column Headers"));
    headers->setCheckable(true);
    headers->setChecked(preferences_.metadataExportHeaders);
    connect(headers, &QAction::toggled, this, [this](bool enabled) {
        preferences_.metadataExportHeaders = enabled;
        profile_.savePreferences(preferences_);
    });
    menu.addSeparator();
    const bool filesOnline = !selection.isEmpty() && editPaths.size() == selection.size();
    menu.addAction(tr("Cut Files"), this, [this] { setFileClipboard(true); })->setEnabled(filesOnline);
    menu.addAction(tr("Copy Files"), this, [this] { setFileClipboard(false); })->setEnabled(filesOnline);
    if (!globalMode_ && !openingFiles_)
        menu.addAction(tr("Paste Files"), this, &MainWindow::pasteFiles);
    auto *rename = menu.addAction(tr("Rename File…"), this, &MainWindow::renameSelectedFile);
    rename->setEnabled(filesOnline && selection.size() == 1);
    menu.addAction(tr("Move to Trash…"), this, &MainWindow::trashSelectedFiles)->setEnabled(filesOnline);
    auto *locate = menu.addAction(tr("Show in File Manager"), this,
        [this, file] { showInFileManager(file.path, this); });
    locate->setEnabled(!file.offline);
    locate->setToolTip(tr("Shift+right-click a row does the same thing without opening this menu."));
    menu.exec(table_->viewport()->mapToGlobal(position));
}

void MainWindow::setFileClipboard(bool move)
{
    QStringList paths;
    for (const auto &file : selectedFiles()) {
        if (file.offline) {
            statusBar()->showMessage(tr("Some selected files are offline."), 5000);
            return;
        }
        paths.append(file.path);
    }
    if (paths.isEmpty())
        return;
    QApplication::clipboard()->setMimeData(fileClipboardData(paths, move));
    statusBar()->showMessage(move ? tr("Cut %n file(s).", nullptr, paths.size()) : tr("Copied %n file(s).", nullptr, paths.size()), 4000);
}

void MainWindow::pasteFiles()
{
    if (globalMode_ || openingFiles_ || !QFileInfo(session_.directory).isDir()) {
        statusBar()->showMessage(tr("Open a destination folder before pasting files."), 5000);
        return;
    }
    bool move = false;
    const auto paths = clipboardFiles(QApplication::clipboard()->mimeData(), move);
    if (paths.isEmpty()) {
        statusBar()->showMessage(tr("The clipboard does not contain local files."), 5000);
        return;
    }
    BatchTarget target;
    target.name = move ? tr("Paste Cut Files") : tr("Paste Copied Files");
    target.directory = session_.directory;
    target.operation = move ? BatchOperation::Move : BatchOperation::Copy;
    target.clipboard = true;
    QString error;
    if (batch_->enqueue(target, paths, error)) {
        batch_->show();
        if (move)
            QApplication::clipboard()->clear();
        statusBar()->showMessage(tr("Pasting %n file(s)…", nullptr, paths.size()), 5000);
    } else {
        showStatusError(error);
    }
}

void MainWindow::renameSelectedFile()
{
    const auto selected = selectedFiles();
    if (selected.size() != 1 || selected.constFirst().offline)
        return;
    const auto path = selected.constFirst().path;
    const QFileInfo original(path);
    const auto oldName = original.fileName();
    if (!original.isFile())
        return;
    if (metadataWrite_.isRunning()) {
        statusBar()->showMessage(tr("Wait for the metadata update before renaming this file."), 5000);
        return;
    }
    QInputDialog dialog(this);
    dialog.setWindowTitle(tr("Rename File"));
    dialog.setLabelText(tr("New file name"));
    dialog.setTextValue(oldName);
    if (auto *input = dialog.findChild<QLineEdit *>()) {
        const auto suffix = oldName.lastIndexOf(u'.');
        input->setSelection(0, suffix > 0 ? suffix : oldName.size());
    }
    while (dialog.exec() == QDialog::Accepted) {
        const auto name = dialog.textValue().trimmed();
        if (name == oldName)
            return;
        if (name.isEmpty() || name == u"." || name == u".." || name.contains(u'/') || name.contains(u'\\')
            || name.contains(QChar::Null)
#ifdef Q_OS_WIN
            || name.endsWith(u'.') || std::any_of(name.cbegin(), name.cend(), [](QChar letter) {
                return letter.unicode() < 32 || QStringView(u":*?\"<>|").contains(letter);
            })
#endif
            ) {
            dialog.setLabelText(tr("Enter a valid file name without a directory."));
            continue;
        }
        const auto target = original.dir().filePath(name);
        const bool wasPlayingSource = path == playingPath_;
        const auto position = position_;
        const bool active = wasPlayingSource && activePlayback_;
        const bool paused = pausedPlayback_;
        if (active)
            playback_->closeSource();
        QString error;
        if (!renameFile(path, target, error)) {
            if (active)
                reopenRenamedPlayback(path, position, paused);
            dialog.setLabelText(tr("Could not rename the file. %1").arg(error));
            continue;
        }
        userTagEdit_.waitForFinished();
        const bool tagsMoved = renameUserTagPath(profile_.userTagDatabase(), path, target, error);
        if (wasPlayingSource) {
            if (active) {
                reopenRenamedPlayback(target, position, paused);
            } else {
                playingPath_ = target;
                waveformReady_ = false;
                if (isVisible())
                    loadWaveform();
                updateTransport();
            }
        }
        auto rows = files_->files();
        const QFileInfo renamed(target);
        for (auto &file : rows) {
            if (file.path == path)
                file = {target, renamed.size(), renamed.lastModified().toMSecsSinceEpoch()};
        }
        files_->setFiles(std::move(rows));
        restoreSelection(target);
        if (!openingFiles_ && !globalMode_)
            refresh();
        if (!preferences_.indexRoots.isEmpty())
            indexChanges_->start();
        if (!tagsMoved)
            showStatusError(tr("The file was renamed. User tags could not be moved. %1").arg(error));
        return;
    }
}

void MainWindow::reopenRenamedPlayback(const QString &path, qint64 position, bool paused)
{
    playingPath_ = path;
    position_ = position;
    activePlayback_ = true;
    pausedPlayback_ = paused;
    triggeredPlayback_ = false;
    waveformReady_ = false;
    files_->setPlayingPath(path);
    playback_->audition(path, position, true, std::nullopt, paused);
    if (isVisible())
        loadWaveform();
    updateTransport();
}

void MainWindow::trashSelectedFiles()
{
    const auto selection = selectedFiles();
    if (selection.isEmpty() || trashFiles_.isRunning()
        || std::any_of(selection.cbegin(), selection.cend(), [](const AudioFile &file) { return file.offline; }))
        return;
    if (metadataWrite_.isRunning()) {
        statusBar()->showMessage(tr("Wait for the metadata update before moving files to Trash."), 5000);
        return;
    }
    if (QMessageBox::question(this, tr("Move to Trash"), tr("Move %n selected file(s) to the system Trash?", nullptr, selection.size()),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
        return;
    if (std::any_of(selection.cbegin(), selection.cend(), [this](const AudioFile &file) { return file.path == playingPath_; })) {
        stopPlayback();
        playback_->closeSource();
    }
    // A tag edit in flight owns the database connection; wait for it so the
    // cleanup below sees every tag the user just wrote.
    userTagEdit_.waitForFinished();
    trashFiles_.setFuture(QtConcurrent::run([selection, database = profile_.userTagDatabase()] {
        QStringList failures;
        QStringList trashed;
        for (const auto &file : selection) {
            QFile source(file.path);
            if (source.moveToTrash())
                trashed.append(file.path);
            else
                failures.append(tr("%1\n%2").arg(file.path, source.errorString()));
        }
        // Trash is not a rename, so nothing else would ever retire these rows;
        // leaving them behind would resurrect the tags if a file of the same
        // path reappeared. One transaction covers the whole selection.
        QString tagError;
        if (!database.isEmpty() && !forgetUserTagPaths(database, trashed, tagError))
            failures.append(tr("User tags for the trashed files could not be removed.\n%1").arg(tagError));
        return failures;
    }));
}

bool MainWindow::ensureSimilarityReady(const QString &path)
{
    if (path.isEmpty())
        return false;
    const auto directory = QFileInfo(path).absolutePath();
    const auto covered = std::any_of(preferences_.indexRoots.cbegin(), preferences_.indexRoots.cend(),
        [&directory](const QString &root) {
            const auto clean = QDir::cleanPath(root);
            return directory == clean || directory.startsWith(clean + u'/');
        });
    if (covered && preferences_.indexAcoustics) {
        findSimilarSounds(path);
        return true;
    }

    // The chain that used to gate this feature - index the folder from the
    // tree, switch to Global, open Index Folders, tick Analyze Acoustics - was
    // never visible in one place. The command asks once and does those steps.
    QMessageBox box(this);
    box.setIcon(QMessageBox::Question);
    box.setWindowTitle(tr("Find Similar Sounds"));
    box.setText(tr("Similarity search compares acoustic features, so it needs this folder in the search "
                   "index with acoustic analysis switched on."));
    QStringList steps;
    if (!covered)
        steps.append(tr("add %1 to the index").arg(QDir::toNativeSeparators(directory)));
    if (!preferences_.indexAcoustics)
        steps.append(tr("analyze acoustics while indexing"));
    box.setInformativeText(tr("Somium will %1. The first pass can take a while for a large folder, and the "
                              "results come from the indexed folders only.").arg(steps.join(tr(" and "))));
    auto *go = box.addButton(tr("Index and Search"), QMessageBox::AcceptRole);
    box.addButton(QMessageBox::Cancel);
    box.exec();
    if (box.clickedButton() != go)
        return false;

    if (!covered)
        preferences_.indexRoots.append(QDir::cleanPath(directory));
    preferences_.indexAcoustics = true;
    if (!profile_.savePreferences(preferences_))
        showStatusError(tr("Could not save the similarity search settings."));
    updateFolderMarkers();
    indexOffset_ = 0;
    // One rebuild carries both changes; adding the root and the analysis switch
    // separately would read the whole library twice.
    rebuildIndex();
    updateEmptyState();
    findSimilarSounds(path);
    return true;
}

void MainWindow::findSimilarSounds(const QString &path)
{
    if (!globalMode_)
        globalSearch_->setChecked(true);
    similarSound_ = path;
    clearSimilarity_->setToolTip(tr("Similar to %1").arg(QFileInfo(path).fileName()));
    clearSimilarity_->show();
    table_->sortByColumn(-1, Qt::AscendingOrder);
    indexOffset_ = 0;
    activeFacets_.clear();
    const QSignalBlocker block(search_);
    search_->clear();
    applySearchText();
}

namespace {

// The column groups the header menu and the column manager both present. Kept
// in one place so a field added to the model cannot appear in one surface and
// go missing from the other.
QList<std::pair<QString, QList<int>>> fileColumnGroups()
{
    return {
        {MainWindow::tr("Standard"), {FileModel::Name, FileModel::Description, FileModel::Comment,
                                      FileModel::Software}},
        {MainWindow::tr("Number"), {FileModel::TrackNumber, FileModel::DiscNumber, FileModel::BeatCount}},
        {MainWindow::tr("Title"), {FileModel::Title, FileModel::Subtitle, FileModel::OriginalTitle}},
        {MainWindow::tr("Artist"), {FileModel::Artist, FileModel::AlbumArtist, FileModel::Composer,
                                    FileModel::Lyricist, FileModel::Engineer}},
        {MainWindow::tr("Album"), {FileModel::Album, FileModel::OriginalAlbum, FileModel::Library}},
        {MainWindow::tr("Category"), {FileModel::Genre, FileModel::Category, FileModel::Subcategory,
                                      FileModel::Keywords, FileModel::Subject, FileModel::FxName,
                                      FileModel::Source}},
        {MainWindow::tr("File"), {FileModel::Size, FileModel::Extension}},
        {MainWindow::tr("Path"), {FileModel::Parent, FileModel::Path}},
        {MainWindow::tr("Audio Attributes"), {FileModel::Duration, FileModel::SampleRate, FileModel::Channels,
                                              FileModel::BitDepth, FileModel::Codec, FileModel::ChannelLayout,
                                              FileModel::Bitrate, FileModel::Lossless, FileModel::LoopType}},
        {MainWindow::tr("Music Attributes"), {FileModel::Bpm, FileModel::MusicalKey, FileModel::Scale,
                                              FileModel::RootNote, FileModel::TimeSignature}},
        {MainWindow::tr("Date and Time"), {FileModel::Date, FileModel::Year, FileModel::Modified}},
        {MainWindow::tr("BWF/iXML/CART"), {FileModel::Originator, FileModel::OriginatorReference,
                                          FileModel::OriginationDate, FileModel::OriginationTime,
                                          FileModel::TimeReference, FileModel::BwfVersion, FileModel::Umid,
                                          FileModel::CodingHistory, FileModel::Project, FileModel::Scene,
                                          FileModel::Take, FileModel::Tape, FileModel::IxmlNote,
                                          FileModel::MasterSpeed, FileModel::TimecodeRate,
                                          FileModel::TimecodeFlag, FileModel::IxmlVersion,
                                          FileModel::BwfUid, FileModel::FamilyUid, FileModel::Ubits,
                                          FileModel::LocationType, FileModel::LocationTime,
                                          FileModel::TakeType}},
        {MainWindow::tr("Recording"), {FileModel::Microphone}},
        {MainWindow::tr("Origin"), {FileModel::Publisher, FileModel::Copyright, FileModel::Manufacturer,
                                    FileModel::Designer, FileModel::ArchivalLocation, FileModel::Commissioned}},
        {MainWindow::tr("Statistics"), {FileModel::IntegratedLoudness, FileModel::LoudnessRange,
                                        FileModel::MaxTruePeak, FileModel::MaxMomentaryLoudness,
                                        FileModel::MaxShortTermLoudness, FileModel::ReplayGainTrackGain,
                                        FileModel::ReplayGainTrackPeak, FileModel::ReplayGainAlbumGain,
                                        FileModel::ReplayGainAlbumPeak, FileModel::ReplayGainReferenceLoudness,
                                        FileModel::R128TrackGain, FileModel::R128AlbumGain}},
        {MainWindow::tr("Expert"), {FileModel::Markers, FileModel::MidiFormat, FileModel::MidiTracks,
                                     FileModel::MidiTrackDetails}},
    };
}

} // namespace

void MainWindow::showColumnMenu(const QPoint &position)
{
    auto *header = table_->horizontalHeader();
    QMenu menu(header);
    // The submenus only carry names; the dialog is the surface with room to
    // search and with a count of what is actually visible.
    auto *manage = menu.addAction(tr("Manage Columns…"), this, &MainWindow::showColumnManager);
    manage->setToolTip(tr("Search every column and choose which ones the table shows."));
    menu.addSeparator();
    for (const auto &[title, columns] : fileColumnGroups()) {
        auto *submenu = menu.addMenu(title);
        for (int column : columns) {
            auto *action = submenu->addAction(files_->headerData(column, Qt::Horizontal, Qt::DisplayRole).toString());
            action->setCheckable(true);
            action->setChecked(!table_->isColumnHidden(column));
            connect(action, &QAction::toggled, this, [this, column](bool visible) {
                table_->setColumnHidden(column, !visible);
                columnSave_->start();
                if (visible && column >= FileModel::Duration)
                    inspectFilterMetadata();
            });
        }
    }
    menu.addSeparator();
    auto *presets = menu.addMenu(tr("Column Presets"));
    const auto applyPreset = [this, header](int preset) {
        const std::array defaultColumns{FileModel::Name, FileModel::Size, FileModel::Duration,
                                        FileModel::Title, FileModel::Artist, FileModel::Modified};
        for (int column = 0; column < FileModel::ColumnCount; ++column) {
            header->moveSection(header->visualIndex(column), column);
            const bool visible = preset == 0
                ? std::find(defaultColumns.cbegin(), defaultColumns.cend(), column) != defaultColumns.cend()
                : column == FileModel::Name || column == FileModel::Parent
                    || (preset == 1 && (column == FileModel::Extension || column == FileModel::Path))
                    || (preset == 2 && (column == FileModel::Extension || column == FileModel::Duration
                                        || column == FileModel::SampleRate || column == FileModel::Channels
                                        || column == FileModel::Description));
            table_->setColumnHidden(column, !visible);
        }
        if (preset == 0) {
            for (int position = 0; position < int(defaultColumns.size()); ++position)
                header->moveSection(header->visualIndex(defaultColumns[position]), position);
        }
        table_->sortByColumn(-1, Qt::AscendingOrder);
        columnSave_->start();
        if (preset == 2)
            inspectFilterMetadata();
    };
    presets->addAction(tr("Folder View"), this, [applyPreset] { applyPreset(0); });
    presets->addAction(tr("Path View"), this, [applyPreset] { applyPreset(1); });
    presets->addAction(tr("Sound Effects View"), this, [applyPreset] { applyPreset(2); });
    presets->addSeparator();
    presets->addAction(tr("Reset to Default"), this, [applyPreset] { applyPreset(0); });
    menu.addSeparator();
    // The marks are drawn beside every name and explained nowhere; this is the
    // menu a reader opens when a column looks wrong.
    menu.addAction(tr("What the Marks Mean…"), this, [this] { showHelp(HelpDialog::Page::Marks); });
    menu.exec(header->viewport()->mapToGlobal(position));
}

void MainWindow::showColumnManager()
{
    QList<ColumnManagerDialog::Column> columns;
    columns.reserve(FileModel::ColumnCount);
    for (const auto &[group, members] : fileColumnGroups()) {
        for (int column : members) {
            if (column < 0 || column >= FileModel::ColumnCount)
                continue;
            columns.append({files_->headerData(column, Qt::Horizontal, Qt::DisplayRole).toString(), group,
                            !table_->isColumnHidden(column)});
        }
    }
    ColumnManagerDialog dialog(std::move(columns), this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const auto visible = dialog.visibleColumns();
    for (int column = 0; column < FileModel::ColumnCount; ++column) {
        const bool shown = column == FileModel::Name || visible.contains(column);
        table_->setColumnHidden(column, !shown);
    }
    columnSave_->start();
    inspectFilterMetadata();
}

void MainWindow::startPresetMetadataExport(QList<AudioFile> selection, const MetadataExportPreset &preset, bool toFile)
{
    const auto scope = preset.fields.isEmpty() && preset.format != MetadataFormat::Template
        ? MetadataScope::VisibleColumns : MetadataScope::Custom;
    startMetadataExport(std::move(selection), preset.format, scope, toFile, preset.fields, preset.pattern);
}

void MainWindow::startMetadataExport(QList<AudioFile> selection, MetadataFormat format, MetadataScope scope, bool toFile,
                                     QStringList columns, QString pattern)
{
    if (selection.isEmpty())
        return;
    if (metadataExportPending_) {
        statusBar()->showMessage(tr("Metadata export is in progress."), 4000);
        return;
    }
    QList<QList<MetadataField>> cachedFields;
    const bool useFolderCache = !globalMode_ && preferences_.folderScanMode == FolderScanMode::Cache;
    if (useFolderCache || std::any_of(selection.cbegin(), selection.cend(), [](const AudioFile &file) { return file.offline; })) {
        cachedFields.reserve(selection.size());
        for (const auto &file : std::as_const(selection)) {
            const auto row = (useFolderCache || file.offline) ? files_->indexForPath(file.path).row() : -1;
            cachedFields.append(row >= 0 && row < files_->metadata().size()
                ? files_->metadata().at(row).cachedFields : QList<MetadataField>{});
        }
    }
    QString destination;
    if (toFile) {
        const auto suffix = metadataFormatSuffix(format);
        QFileDialog dialog(this, tr("Export Metadata"), session_.directory,
                           QStringLiteral("%1 (*.%2)").arg(metadataFormatName(format), suffix));
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setDefaultSuffix(suffix);
        dialog.selectFile(QStringLiteral("somium-metadata.%1").arg(suffix));
        if (dialog.exec() != QDialog::Accepted)
            return;
        destination = dialog.selectedFiles().value(0);
        if (destination.isEmpty())
            return;
    }
    if (scope == MetadataScope::VisibleColumns) {
        const auto *header = table_->horizontalHeader();
        for (int visual = 0; visual < header->count(); ++visual) {
            const auto logical = header->logicalIndex(visual);
            if (logical >= 0 && !header->isSectionHidden(logical))
                columns.append(FileModel::columnKey(logical));
        }
    }
    statusBar()->showMessage(tr("Preparing metadata for %1 files…").arg(selection.size()));
    setActivity(Activity::MetadataExport, tr("Exporting metadata for %1 files…").arg(selection.size()), -1);
    metadataExportPending_ = true;
    metadataExport_.setFuture(QtConcurrent::run(&exportPool_, &exportMetadata, std::move(selection), format, scope,
        std::move(columns), preferences_.metadataExportHeaders, preferences_, typography_.languageTag(), destination,
        std::move(cachedFields), std::move(pattern)));
}

void MainWindow::editEmbeddedMetadata(const QStringList &paths)
{
    if (metadataWrite_.isRunning() || metadataWriteProgress_) {
        statusBar()->showMessage(tr("A metadata update is in progress."), 4000);
        return;
    }
    QStringList unique;
    QSet<QString> seen;
    for (const auto &path : paths) {
        if (!seen.contains(path)) {
            seen.insert(path);
            unique.append(path);
        }
    }
    if (unique.isEmpty())
        return;

    QList<TagEditTarget> targets;
    int skipped = 0;
    for (const auto &path : std::as_const(unique)) {
        const auto format = tagWriteFormat(path);
        if (format == TagFormat::Unsupported) {
            ++skipped;
            continue;
        }
        const auto group = std::find_if(targets.begin(), targets.end(), [format](const TagEditTarget &target) {
            return target.format == format;
        });
        if (group == targets.end())
            targets.append({format, {path}});
        else
            group->paths.append(path);
    }
    if (targets.isEmpty()) {
        statusBar()->showMessage(tr("The selected files do not support embedded metadata editing."), 6000);
        return;
    }

    const auto fallback = tagEncodingForFile(preferences_, unique.constFirst());
    const auto language = typography_.languageTag();
    EmbeddedMetadataDialog dialog(this, targets,
        [fallback, language](const QString &path) {
            QHash<QString, QString> values;
            const auto properties = mediaProperties(path, fallback, language);
            for (const auto &tag : properties.tags) {
                const auto value = tag.value.toString();
                const auto existing = values.constFind(tag.key);
                if (existing == values.cend())
                    values.insert(tag.key, value);
                else if (existing->isEmpty() && !value.isEmpty())
                    values.insert(tag.key, value);
            }
            return values;
        }, skipped);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const auto groups = dialog.edits();
    if (groups.isEmpty())
        return;
    int count = 0;
    for (const auto &group : groups)
        count += int(group.paths.size());
    startMetadataOperation(tr("Writing embedded metadata…"), count,
        [journal = profile_.metadataJournal(), groups, keep = dialog.keepBackup()](const TagWriteCallbacks &callbacks) {
            return writeTagGroups(journal, groups, keep, callbacks);
        });
}

void MainWindow::editUserTags(const QStringList &paths)
{
    if (paths.isEmpty())
        return;
    if (userTagEdit_.isRunning()) {
        statusBar()->showMessage(tr("A user tag update is in progress."), 4000);
        return;
    }
    UserTagsDialog dialog(this, profile_.userTagDatabase(), paths);
    if (dialog.exec() != QDialog::Accepted)
        return;
    statusBar()->showMessage(tr("Updating user tags for %n file(s)…", nullptr, int(paths.size())));
    setActivity(Activity::UserTags, tr("Updating user tags for %n file(s)…", nullptr, int(paths.size())), -1);
    userTagEdit_.setFuture(QtConcurrent::run(
        [database = profile_.userTagDatabase(), paths, names = dialog.tags(), removing = dialog.removeTags()] {
            QString error;
            if (changeUserTags(database, paths, names, removing, error))
                return QString{};
            return error.isEmpty() ? tr("Could not update user tags.") : error;
        }));
}

void MainWindow::finishUserTagEdit()
{
    clearActivity(Activity::UserTags);
    const auto error = userTagEdit_.result();
    if (!error.isEmpty()) {
        showStatusError(tr("Could not update user tags. %1").arg(error));
        return;
    }
    if (!globalMode_ && preferences_.folderScanMode == FolderScanMode::Cache && !openingFiles_) {
        refresh();
    } else if (!globalMode_) {
        searchMetadata_.cancel();
        searchMetadata_.setFuture({});
        filtered_->setSearchMetadata({});
        inspectFilterMetadata();
    }
    metadata_->inspect(nullptr, preferences_.tagEncoding, {});
    updateMetadata();
    if (!preferences_.indexRoots.isEmpty())
        rebuildIndex();
    statusBar()->showMessage(tr("User tags updated."), 6000);
}

void MainWindow::recoverEmbeddedMetadata()
{
    const auto journal = profile_.metadataJournal();
    if (!metadataWrite_.isRunning() && !metadataWriteProgress_ && QFileInfo::exists(journal))
        metadataWrite_.setFuture(QtConcurrent::run([journal] { return recoverTagWrite(journal); }));
}

void MainWindow::startMetadataOperation(const QString &label, int count,
                                        std::function<TagWriteResult(const TagWriteCallbacks &)> operation)
{
    if (metadataWrite_.isRunning() || metadataWriteProgress_) {
        statusBar()->showMessage(tr("A metadata operation is in progress."), 4000);
        return;
    }
    metadataWriteProgress_ = new QProgressDialog(label, tr("Cancel"), 0, count, this);
    metadataWriteProgress_->setMinimumDuration(400);
    metadataWriteProgress_->setWindowModality(Qt::NonModal);
    metadataWriteProgress_->setValue(0);
    cancelMetadataWrite_ = std::make_shared<std::atomic_bool>(false);
    connect(metadataWriteProgress_, &QProgressDialog::canceled, this, [cancel = cancelMetadataWrite_] {
        cancel->store(true);
    });
    connect(&metadataWrite_, &QFutureWatcher<TagWriteResult>::progressValueChanged,
            metadataWriteProgress_, &QProgressDialog::setValue);
    metadataWrite_.setFuture(QtConcurrent::run([operation = std::move(operation), count, cancel = cancelMetadataWrite_](
        QPromise<TagWriteResult> &promise) {
        promise.setProgressRange(0, count);
        const TagWriteCallbacks callbacks{
            [cancel] { return cancel->load(); },
            [&promise](int completed, int) { promise.setProgressValue(completed); },
            {},
        };
        promise.addResult(operation(callbacks));
    }));
}

void MainWindow::finishMetadataWrite()
{
    const auto future = metadataWrite_.future();
    if (metadataWriteProgress_) {
        metadataWriteProgress_->deleteLater();
        metadataWriteProgress_ = nullptr;
    }
    cancelMetadataWrite_.reset();
    if (future.resultCount() == 0)
        return;
    const auto result = future.result();
    if (!result.changed.isEmpty()) {
        if (openingFiles_) {
            const auto selected = selectedPath();
            const QSet<QString> updated(result.changed.cbegin(), result.changed.cend());
            auto rows = files_->files();
            for (auto &row : rows) {
                if (!updated.contains(row.path))
                    continue;
                const QFileInfo info(row.path);
                row.size = info.size();
                row.modifiedMs = info.lastModified().toMSecsSinceEpoch();
            }
            files_->setFiles(std::move(rows));
            restoreSelection(selected);
        } else {
            refresh();
        }
        metadata_->inspect(nullptr, preferences_.tagEncoding, {});
        updateMetadata();
        if (!preferences_.indexRoots.isEmpty())
            indexChanges_->start();
    }
    const auto summary = result.inspection ? tr("Verified %n metadata header(s).", nullptr, result.verified)
        : tr("Updated %1 files. %2 already matched.").arg(result.changed.size()).arg(result.unchanged);
    if (!result.errors.isEmpty()) {
        const auto title = result.recoveryPending ? tr("Metadata recovery needs attention")
            : result.inspection ? tr("Metadata verification found problems") : tr("Metadata write finished with errors");
        statusBar()->showMessage(title, 10000);
        if (isVisible()) {
            auto *box = new QMessageBox(QMessageBox::Warning, tr("Embedded Metadata"), title, QMessageBox::Ok, this);
            box->setInformativeText(summary);
            box->setDetailedText(result.errors.join(QStringLiteral("\n\n")));
            box->setAttribute(Qt::WA_DeleteOnClose);
            box->open();
        }
    } else if (result.canceled) {
        statusBar()->showMessage(tr("Metadata operation canceled. %1").arg(summary), 8000);
    } else if (result.inspection || !result.changed.isEmpty() || result.unchanged) {
        statusBar()->showMessage(summary, 8000);
    }
}

void MainWindow::updateEmptyState()
{
    if (!libraryPages_ || !libraryEmpty_ || !emptyTitle_)
        return;
    const auto show = [this](const QString &title, const QString &body,
                             const QList<QPushButton *> &actions) {
        emptyTitle_->setText(title);
        emptyBody_->setText(body);
        for (auto *button : {emptyOpen_, emptyHome_, emptyAddIndex_, emptyRecursive_,
                             emptyClearFilter_, emptyShowFolder_, emptyRefresh_})
            button->setVisible(actions.contains(button));
        libraryPages_->setCurrentWidget(libraryEmpty_);
    };
    const auto showTable = [this] { libraryPages_->setCurrentWidget(table_); };
    const bool hasRoots = !preferences_.indexRoots.isEmpty();
    // Similarity search narrows the folder like a filter, so an empty result
    // from it must offer the same way back.
    const bool filtering = !search_->text().trimmed().isEmpty() || !activeFacets_.isEmpty()
        || !similarSound_.isEmpty();

    if (globalMode_) {
        if (!hasRoots) {
            show(tr("No indexed folders yet"),
                 tr("Global search reads the folders you add to the index. Add one here, "
                    "or go back to browsing this folder."),
                 {emptyAddIndex_, emptyShowFolder_});
            return;
        }
        if (files_->rowCount() > 0) {
            showTable();
            return;
        }
        const auto error = indexError_.isEmpty() ? currentIndexState_.error : indexError_;
        if (!error.isEmpty() && !indexUpdating_) {
            show(tr("The index is unavailable"), error, {emptyRefresh_});
            return;
        }
        if (indexUpdating_) {
            show(tr("Building the search index…"),
                 tr("The first pass through a large folder can take a while. "
                    "Matches appear as they are indexed."), {});
            return;
        }
        if (filtering) {
            show(tr("No matches in the index"),
                 tr("No indexed file matches the current search."),
                 {emptyClearFilter_, emptyShowFolder_});
            return;
        }
        show(tr("The index has no audio files yet"),
             tr("The indexed folders contain no audio files Somium can read. "
                "Add another folder or refresh the index."),
             {emptyAddIndex_, emptyShowFolder_, emptyRefresh_});
        return;
    }

    if (files_->rowCount() > 0) {
        if (filtered_->rowCount() > 0) {
            showTable();
            return;
        }
        show(tr("No files match this filter"),
             tr("None of the %1 files in this folder match the current filter.")
                 .arg(files_->rowCount()),
             {emptyClearFilter_});
        return;
    }
    if (directoryUnavailable_) {
        show(tr("This folder is unavailable"),
             tr("The path may have been moved, renamed, or unmounted."),
             {emptyOpen_, emptyHome_});
        return;
    }
    if (folderCacheMissing_) {
        show(tr("No folder cache for this path"),
             tr("Cache browsing has no snapshot yet. Refresh reads the folder from disk."),
             {emptyRefresh_, emptyOpen_});
        return;
    }
    if (!folderListed_ || scan_.isRunning()) {
        show(tr("Reading folder…"),
             tr("Audio files appear as the folder is read."), {});
        return;
    }
    QList<QPushButton *> actions{emptyOpen_};
    if (!session_.recursive)
        actions.append(emptyRecursive_);
    if (!hasRoots)
        actions.append(emptyAddIndex_);
    if (QDir::cleanPath(session_.directory) != QDir::cleanPath(QDir::homePath()))
        actions.append(emptyHome_);
    show(tr("No audio files in this folder"),
         session_.recursive
            ? tr("This folder and its subfolders contain no audio files Somium can read.")
            : tr("This folder contains no audio files. Turn on Subfolders to include nested folders."),
         actions);
}

void MainWindow::updateStatus()
{
    // The notice describes what the table shows, so every refresh, page and
    // filter change keeps it in step; it hides itself as soon as a row exists.
    updateEmptyState();
    // Routine counts and scan progress own the transient line; failures live
    // in the banner above the workspace and are never overwritten from here.
    if (scansPaused_) {
        statusBar()->showMessage(tr("Background scans paused"));
        updateTrayIcon();
        return;
    }
    if (globalMode_) {
        const auto error = currentIndexState_.error.isEmpty() ? indexError_ : currentIndexState_.error;
        if (preferences_.indexRoots.isEmpty()) {
            statusBar()->showMessage(tr("Add a folder to search the library."));
        } else if (!error.isEmpty() && !indexUpdating_) {
            statusBar()->showMessage(tr("Index unavailable. %1").arg(error));
        } else {
            // The status line names the whole result set; the page readout in
            // the search bar names the slice that is on screen.
            auto status = tr("%1 results · %2 indexed files").arg(pageTotal_).arg(currentIndexState_.files);
            if (!similarSound_.isEmpty())
                status += tr(" · Similar to %1").arg(QFileInfo(similarSound_).fileName());
            if (indexUpdating_)
                status += tr(" · Updating index");
            if (!currentIndexState_.offlineRoots.isEmpty())
                status += tr(" · %1 offline folders").arg(currentIndexState_.offlineRoots.size());
            if (currentIndexState_.coverageLimited)
                status += tr(" · Some paths use periodic refresh");
            statusBar()->showMessage(status);
        }
    } else if (directoryUnavailable_) {
        statusBar()->showMessage(tr("Folder unavailable"));
    } else if (folderCacheMissing_) {
        statusBar()->showMessage(tr("No folder cache. Use Refresh to read the folder."));
    } else {
        auto status = tr("%1 of %2 files").arg(filtered_->matchCount()).arg(files_->rowCount());
        if (searchMetadata_.isRunning())
            status += tr(" · Reading tags");
        statusBar()->showMessage(status);
    }
    updateTrayIcon();
}

void MainWindow::persistSession()
{
    session_.geometry = saveGeometry();
    session_.layout = saveState();
    session_.browserState = browser_ ? browser_->saveState() : QByteArray{};
    session_.playbackPath = playingPath_;
    session_.playbackPosition = position_;
    session_.waveformChannels = waveform_ ? waveform_->channelCount() : 0;
    if (!openingFiles_) {
        session_.selectedPath = globalMode_ ? savedFolderSelection_ : selectedPath();
        session_.cachedRows = globalMode_ ? savedFolder_.files : files_->files();
    }
    if (!profile_.saveSession(session_))
        showStatusError(tr("Could not save the session."));
}

void MainWindow::restoreSelection(const QString &path)
{
    const auto match = filtered_->mapFromSource(files_->indexForPath(path));
    if (match.isValid()) {
        table_->setCurrentIndex(match);
        table_->scrollTo(match);
    }
}

QString MainWindow::selectedPath() const
{
    const auto index = filtered_->mapToSource(table_->currentIndex());
    return index.isValid() ? files_->files().at(index.row()).path : QString{};
}

} // namespace somium
