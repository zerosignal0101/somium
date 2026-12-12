#pragma once

#include "audio/clip.h"
#include "audio/peaks.h"
#include "library/directory.h"
#include "metadata/export.h"
#include "metadata/wavemetadata.h"
#include "metadata/writeback.h"
#include "platform/globalshortcut.h"
#include "search/libraryindex.h"
#include "storage/profile.h"
#include "ui/helpdialog.h"
#include "ui/preferencesdialog.h"
#include "ui/theme.h"
#include "ui/typography.h"

#include <QFutureWatcher>
#include <QElapsedTimer>
#include <QMainWindow>
#include <QPersistentModelIndex>
#include <QPointer>
#include <QSet>
#include <QThreadPool>

#include <atomic>
#include <array>
#include <memory>

class QAction;
class QCheckBox;
class QComboBox;
class QCompleter;
class QMenuBar;
class QFileSystemModel;
class QFileSystemWatcher;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QMenu;
class QSystemTrayIcon;
class QTableView;
class QTemporaryDir;
class QTimer;
class QTreeView;
class QToolButton;
class QProgressDialog;
class QPoint;
class QPushButton;
class QSlider;
class QSpinBox;
class QSplitter;
class QStackedWidget;
class QUndoStack;
class QVBoxLayout;

namespace somium {

class AboutDialog;
class BatchDock;
class ActivityStatus;
class BreadcrumbBar;
class ChannelMeter;
class DockTitleBar;
class ErrorBanner;
class FileModel;
class FileFilterModel;
class FolderBadgeDelegate;
class FramelessOutline;
class GainBar;
class MetadataDock;
class MidiInput;
class Playback;
class SearchLineEdit;
class SpectrumView;
class TextDelegate;
class WaveformView;
class WindowResizeBorder;

class MainWindow final : public QMainWindow
{
    Q_OBJECT

public:
    MainWindow(const Profile &profile, Session session, Preferences preferences);
    ~MainWindow() override;

    void showForRecall(const QString &activationToken = {});
    void toggleVisibility(const QString &activationToken = {});
    void openFiles(const QStringList &paths);
    void start(bool silent);
    void refreshAfterStartup();
    bool cachedViewUsable() const;

signals:
    void cachedViewReady();

protected:
    bool eventFilter(QObject *object, QEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void changeEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    // Background work that deserves the status strip. The one visible task is
    // chosen by updateActivity() in this order, so a recording is never hidden
    // behind a waveform scan, and an index refresh yields to both.
    enum class Activity { Recording, Waveform, ClipExport, MetadataExport, UserTags, Index };
    struct ActivityState
    {
        QString text;
        int percent = -1;
        bool active = false;
    };

    void buildUi();
    void bindShortcut(const QString &id, QAction *action, const QList<QKeySequence> &defaults = {});
    bool applyRecallShortcut(const QString &shortcut);
    void applyTypography();
    void applyFonts();
    void applyTheme();
    void applyMotion();
    void applyCanvasHeight();
    int canvasHeightLimit() const;
    void refreshIcons();
    void setClippedState(bool clipped);
    void rebuildFacetChips();
    void showThemeMenu(QMenu &menu);
    void setBorderlessWindow(bool enabled);
    void setMuted(bool muted);
    void setFolderSidebarVisible(bool visible);
    void showPreferences(PreferencesPage page = PreferencesPage::Typography);
    // Saves the candidate, pushes it into the live widgets, and re-applies the
    // settings that own side effects. It only acts on differences, so pressing
    // Apply and then Save does not rebuild the index twice.
    bool applyPreferences(const Preferences &candidate);
    void syncPreferenceActions();
    void showColumnManager();
    void updateMetadata();
    void buildTransport(QVBoxLayout *layout, QWidget *content);
    void pinPlayPauseWidth();
    void pinClipBadgeWidth();
    void refreshGainLabel();
    void buildMonitorControls(QHBoxLayout *controls, QVBoxLayout *layout, QWidget *content);
    void buildPitchControls(QHBoxLayout *controls, QVBoxLayout *layout, QWidget *content);
    void buildRecordingControls(QHBoxLayout *controls, QWidget *content);
    void updatePitchSpeed();
    void updateSpectrumCapture();
    void playSelection(bool restart);
    void playSelectionOnce();
    void setLoopStartHere();
    void setLoopEndHere();
    void clearLoopRegion();
    void applyLoopRegion();
    void audition(const QString &path, bool restart, std::optional<FrameRange> triggerRange = std::nullopt);
    void openTriggerMapping();
    void togglePlayback();
    void stopPlayback();
    void advancePlayback();
    void loadWaveform();
    void scheduleWaveformDetail();
    void startClipExport(bool slices, bool chooseFolder, quint64 dragRequest = 0);
    void updateTransport();
    void showStatusError(const QString &message);
    void clearStatusError();
    void setActivity(Activity task, const QString &text, int percent = -1);
    void clearActivity(Activity task);
    void updateActivity();
    // The empty table, canvas and docks used to be blank surfaces with no way
    // forward; these keep their notice and its next action in step with the
    // folder, the filter and the index.
    void updateEmptyState();
    void updateCanvasPlaceholder();
    void configureTray();
    void syncTray();
    void updateTrayIcon();
    void hideToTray();
    void switchDirectory(const QString &directory);
    // Directory history and the path strip that exposes it.
    void recordDirectoryVisit(const QString &path);
    void noteRecentFolder(const QString &path);
    void navigateBack();
    void navigateForward();
    void navigateUp();
    void showRecentFolders();
    void syncPathStrip();
    void updateNavigationState();
    void updateFramelessOverlays();
    void skipTrack(int direction);
    void refresh();
    void browseFolder();
    void refreshFolder(bool cacheOnly);
    void applyListing();
    void inspectFilterMetadata(bool force = false, bool refreshCache = false);
    void refreshSelectedMetadata();
    void showFavorites();
    void setFolderIndexed(const QString &path, bool indexed);
    void setFolderFavorite(const QString &path, bool favorite);
    void updateFolderMarkers();
    void applySearchText();
    // Inserts a qualifier or a worked sample at the caret.
    void insertSearchSample(const QString &sample);
    void showFacets();
    void showSavedSearches();
    void setGlobalSearch(bool enabled);
    void showIndexRoots(const QPoint &position);
    void rebuildIndex();
    void watchIndexPaths();
    // The folder view is not the index: an unindexed folder needs its own watch
    // so files that other applications add or change show up without a manual
    // refresh.
    void watchBrowsedFolder(const QStringList &subdirectories);
    void requestIndexPage();
    void applyIndexPage();
    void showFileMenu(const QPoint &position);
    void setFileClipboard(bool move);
    void pasteFiles();
    void renameSelectedFile();
    void reopenRenamedPlayback(const QString &path, qint64 position, bool paused);
    void trashSelectedFiles();
    void findSimilarSounds(const QString &path);
    // Similarity search needs an indexed root and acoustic analysis; when
    // either is missing this offers to set both up and reports whether the
    // search can go ahead.
    bool ensureSimilarityReady(const QString &path);
    void showHelp(HelpDialog::Page page);
    void showAbout();
    // Help → Diagnostics: the environment report, the live log and the two
    // repairs that otherwise mean finding a database by hand.
    void showDiagnostics();
    QString diagnosticsReport() const;
    void resetLibraryIndex();
    void clearCaches();
    // The keyboard reference is assembled from the live bindings, grouped by
    // the menu each command lives in, so a rebound key shows up without anyone
    // editing the help text.
    QList<HelpDialog::ShortcutGroup> shortcutGroups() const;
    QString shortcutGroupTitle(const QAction *action) const;
    void updateScanModeTooltip();
    void showColumnMenu(const QPoint &position);
    void restoreFolderTree();
    void scheduleFolderTreeReveal();
    QModelIndex folderIndexForPath(const QString &path, QModelIndex *waitParent);
    QList<AudioFile> selectedFiles() const;
    void startMetadataExport(QList<AudioFile> selection, MetadataFormat format, MetadataScope scope, bool toFile,
                             QStringList columns = {}, QString pattern = {});
    void startPresetMetadataExport(QList<AudioFile> selection, const MetadataExportPreset &preset, bool toFile);
    void editEmbeddedMetadata(const QStringList &paths);
    void editUserTags(const QStringList &paths);
    void resetWaveformTimeline();
    void applySliceHistory(const QList<FrameRange> &ranges);
    void rewriteSavedSearch(int index, const SavedSearch &search, const QString &text);
    void removeSavedSearch(int index);
    void addSavedSearch(const SavedSearch &search);
    void persistSavedSearches();
    void finishUserTagEdit();
    void recoverEmbeddedMetadata();
    void startMetadataOperation(const QString &label, int count,
                                std::function<TagWriteResult(const TagWriteCallbacks &)> operation);
    void finishMetadataWrite();
    void updateStatus();
    void persistSession();
    void restoreSelection(const QString &path);
    QString selectedPath() const;

    const Profile &profile_;
    Session session_;
    Preferences preferences_;
    QList<ShortcutBinding> shortcutBindings_;
    QList<QAction *> shortcutActions_;
    GlobalShortcut globalShortcut_;
    ThemePack theme_;
    Typography typography_;
    QThreadPool scanPool_;
    QFutureWatcher<DirectoryListing> scan_;
    QThreadPool searchPool_;
    QFutureWatcher<QList<SearchMetadata>> searchMetadata_;
    QFutureWatcher<QList<SearchMetadata>> selectedMetadata_;
    QList<AudioFile> metadataRefreshFiles_;
    std::shared_ptr<std::atomic_bool> throttleScans_ = std::make_shared<std::atomic_bool>();
    QThreadPool indexPool_;
    QFutureWatcher<IndexState> indexState_;
    QFutureWatcher<LibraryVolumes> indexedVolumes_;
    QThreadPool indexSearchPool_;
    QFutureWatcher<IndexResult> indexResults_;
    QThreadPool exportPool_;
    QFutureWatcher<MetadataExport> metadataExport_;
    QFutureWatcher<TagWriteResult> metadataWrite_;
    QFutureWatcher<QString> userTagEdit_;
    QFutureWatcher<QStringList> trashFiles_;
    std::shared_ptr<std::atomic_bool> cancelMetadataWrite_;
    QProgressDialog *metadataWriteProgress_ = nullptr;
    QFutureWatcher<ClipExport> clipExport_;
    std::shared_ptr<QTemporaryDir> clipDragFolder_;
    quint64 clipDragRequest_ = 0;
    QThreadPool peaksPool_;
    QFutureWatcher<WaveformPeaks> peaks_;
    QThreadPool detailPool_;
    QFutureWatcher<WaveformPeaks> detailPeaks_;
    QFutureWatcher<QList<qint64>> snappedPoints_;
    QList<qint64> snapOriginal_;
    quint64 snapRevision_ = 0;
    QTimer *detailTimer_ = nullptr;
    // Reduced motion throttles the two continuous streams the decoder drives:
    // the transport redraw and the meter repaint. Each keeps its own clock so
    // one does not swallow the other's tick.
    QElapsedTimer progressClock_;
    QElapsedTimer meterClock_;
    QFutureWatcher<QList<AudioMarker>> markers_;
    FileModel *files_;
    FileFilterModel *filtered_;
    QLineEdit *directory_ = nullptr;
    QPushButton *browseButton_ = nullptr;
    QToolButton *backButton_ = nullptr;
    QToolButton *forwardButton_ = nullptr;
    QToolButton *upButton_ = nullptr;
    QToolButton *recentButton_ = nullptr;
    BreadcrumbBar *breadcrumb_ = nullptr;
    QAction *backAction_ = nullptr;
    QAction *forwardAction_ = nullptr;
    QAction *upAction_ = nullptr;
    QStringList directoryHistory_;
    int directoryHistoryIndex_ = -1;
    bool navigatingHistory_ = false;
    FramelessOutline *frameOutline_ = nullptr;
    std::unique_ptr<WindowResizeBorder> resizeBorder_;
    bool frameless_ = false;
    QElapsedTimer menuBarClick_;
    QPoint menuBarClickPos_;
    QWidget *windowControls_ = nullptr;
    QToolButton *winMove_ = nullptr;
    QToolButton *winMin_ = nullptr;
    QToolButton *winMax_ = nullptr;
    QToolButton *winClose_ = nullptr;
    QFileSystemModel *folderModel_ = nullptr;
    QWidget *navigation_ = nullptr;
    QToolButton *sidebarToggle_ = nullptr;
    QAction *foldersSidebarAction_ = nullptr;
    // The checkable items that stand in for a preference. They are kept so an
    // applied dialog can pull their state back in step without the menus
    // owning a second copy of the setting.
    QAction *borderlessAction_ = nullptr;
    QAction *splitChannelsAction_ = nullptr;
    QAction *trayAction_ = nullptr;
    QAction *escapeHidesAction_ = nullptr;
    QAction *doubleClickAction_ = nullptr;
    QAction *keepPositionAction_ = nullptr;
    QAction *throttleScansAction_ = nullptr;
    QList<QAction *> playbackModeActions_;
    QList<QAction *> snapActions_;
    QMenu *scanModeMenu_ = nullptr;
    QAction *similarAction_ = nullptr;
    QTreeView *folderTree_ = nullptr;
    FolderBadgeDelegate *folderBadges_ = nullptr;
    bool folderTreePathLoading_ = false;
    bool folderTreeRetryPending_ = false;
    bool folderTreeRevealPending_ = false;
    int folderTreeRevealGeneration_ = 0;
    QPersistentModelIndex folderTreeWaitParent_;
    SearchLineEdit *search_ = nullptr;
    QCompleter *completion_ = nullptr;
    QPointer<HelpDialog> help_;
    QPointer<AboutDialog> about_;
    QPointer<QDialog> diagnostics_;
    QLabel *searchError_ = nullptr;
    QWidget *facetChipsBar_ = nullptr;
    QHBoxLayout *facetChipsLayout_ = nullptr;
    QPushButton *globalSearch_ = nullptr;
    QPushButton *dimMatches_ = nullptr;
    QPushButton *previousPage_ = nullptr;
    QPushButton *nextPage_ = nullptr;
    QLabel *pageStatus_ = nullptr;
    qint64 pageTotal_ = 0;
    QToolButton *indexRoots_ = nullptr;
    QPushButton *clearSimilarity_ = nullptr;
    QToolButton *facetButton_ = nullptr;
    QToolButton *savedSearches_ = nullptr;
    QToolButton *favorites_ = nullptr;
    QCheckBox *recursive_ = nullptr;
    QTableView *table_ = nullptr;
    TextDelegate *tableDelegate_ = nullptr;
    QStackedWidget *libraryPages_ = nullptr;
    QWidget *libraryEmpty_ = nullptr;
    QLabel *emptyTitle_ = nullptr;
    QLabel *emptyBody_ = nullptr;
    QPushButton *emptyOpen_ = nullptr;
    QPushButton *emptyHome_ = nullptr;
    QPushButton *emptyAddIndex_ = nullptr;
    QPushButton *emptyRecursive_ = nullptr;
    QPushButton *emptyClearFilter_ = nullptr;
    QPushButton *emptyShowFolder_ = nullptr;
    QPushButton *emptyRefresh_ = nullptr;
    BatchDock *batch_ = nullptr;
    MetadataDock *metadata_ = nullptr;
    QList<DockTitleBar *> dockTitles_;
    Playback *playback_;
    MidiInput *midi_ = nullptr;
    QPointer<QWidget> mappingDialog_;
    QUndoStack *history_ = nullptr;
    QAction *undoAction_ = nullptr;
    QAction *redoAction_ = nullptr;
    QList<FrameRange> sliceBaseline_;
    bool applyingSliceHistory_ = false;
    bool resettingTimeline_ = false;
    bool sliceCommandsInHistory_ = false;
    bool triggeredPlayback_ = false;
    WaveformView *waveform_ = nullptr;
    SpectrumView *spectrum_ = nullptr;
    QWidget *canvasStrip_ = nullptr;
    QSplitter *browser_ = nullptr;
    QStackedWidget *visualization_ = nullptr;
    QWidget *canvasEmpty_ = nullptr;
    QLabel *canvasEmptyLabel_ = nullptr;
    QComboBox *visualizationPicker_ = nullptr;
    QLabel *track_ = nullptr;
    QLabel *timecode_ = nullptr;
    QLabel *format_ = nullptr;
    QPushButton *clipBadge_ = nullptr;
    bool clippedState_ = false;
    ChannelMeter *channelMeter_ = nullptr;
    QPushButton *playPause_ = nullptr;
    QPushButton *previousTrack_ = nullptr;
    QPushButton *nextTrack_ = nullptr;
    QToolButton *muteButton_ = nullptr;
    bool muted_ = false;
    int gainBeforeMute_ = 0;
    QPushButton *stopButton_ = nullptr;
    QToolButton *loopButton_ = nullptr;
    QPushButton *pointAButton_ = nullptr;
    QPushButton *pointBButton_ = nullptr;
    QToolButton *clearRegionButton_ = nullptr;
    QToolButton *monitorButton_ = nullptr;
    QToolButton *pitchToggle_ = nullptr;
    QToolButton *recordButton_ = nullptr;
    QToolButton *scanModeButton_ = nullptr;
    QLabel *outputStatus_ = nullptr;
    QList<QLabel *> loudnessNumericLabels_;
    QWidget *correlationMeter_ = nullptr;
    QAction *playPauseAction_ = nullptr;
    GainBar *gainBar_ = nullptr;
    QLabel *gainLabel_ = nullptr;
    QAction *recordPlayback_ = nullptr;
    bool recording_ = false;
    bool recordingFinishing_ = false;
    QSpinBox *pitchSemitones_ = nullptr;
    QSpinBox *pitchCents_ = nullptr;
    QSpinBox *speedPercent_ = nullptr;
    QCheckBox *lockPitchSpeed_ = nullptr;
    QCheckBox *exportPitchSpeed_ = nullptr;
    QTimer *applyPitchSpeed_ = nullptr;
    QSystemTrayIcon *tray_;
    QTimer *trayPoll_;
    QTimer *columnSave_;
    QFileSystemWatcher *indexWatcher_;
    QFileSystemWatcher *folderWatcher_;
    QTimer *folderWatchDebounce_;
    QTimer *indexChanges_;
    QTimer *indexReconcile_;
    QTimer *indexVolumePoll_;
    bool firstPaint_ = true;
    bool measuringRecall_ = false;
    bool leavingViaTray_ = false;
    bool openingFiles_ = false;
    bool directoryUnavailable_ = false;
    bool folderListingReady_ = false;
    // A cache hit or a completed scan has produced a listing for the current
    // folder, empty or not. The empty notice uses it to tell "nothing here"
    // apart from "not read yet".
    bool folderListed_ = false;
    bool folderCacheMissing_ = false;
    bool folderMetadataRefreshPending_ = false;
    bool scansPaused_ = false;
    bool rescanFolderMetadata_ = false;
    bool globalMode_ = false;
    bool indexUpdating_ = false;
    bool indexDirty_ = false;
    bool indexQueried_ = false;
    QSet<QString> forceIndexMetadata_;
    int indexOffset_ = 0;
    QByteArray folderColumns_;
    QString indexError_;
    QString similarSound_;
    IndexState currentIndexState_;
    QString folderQueryText_;
    QString globalQueryText_;
    QStringList activeFacets_;
    Query globalQuery_;
    DirectoryListing savedFolder_;
    QString savedFolderSelection_;
    QString playingPath_;
    qint64 position_ = 0;
    qint64 duration_ = 0;
    qint64 auditionStarted_ = 0;
    qint64 loopStart_ = -1;
    qint64 loopEnd_ = -1;
    bool activePlayback_ = false;
    bool pausedPlayback_ = false;
    bool transportPlaying_ = false;
    bool transportRecording_ = false;
    bool waveformReady_ = false;
    bool auditionAwaitingOutput_ = false;
    bool mouseAuditions_ = false;
    bool volumeDirty_ = false;
    bool metadataExportPending_ = false;
    bool clipExportPending_ = false;
    ActivityStatus *activity_ = nullptr;
    ErrorBanner *errorBanner_ = nullptr;
    std::array<ActivityState, 6> activities_{};
    int playbackRate_ = 0;
    int playbackChannels_ = 0;
    qint64 recordedFrames_ = 0;
    bool applyingFonts_ = false;
    int pendingSeeks_ = 0;
};

} // namespace somium
