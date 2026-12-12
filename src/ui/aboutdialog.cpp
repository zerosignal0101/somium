#include "ui/aboutdialog.h"

#include "ui/icons.h"
#include "ui/metrics.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QFrame>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QSysInfo>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <utility>

namespace somium {
namespace {

QString compilerName()
{
    // Clang defines the GCC version macros too, so it has to come first.
#if defined(Q_CC_CLANG)
    return QStringLiteral("Clang %1.%2.%3").arg(__clang_major__).arg(__clang_minor__).arg(__clang_patchlevel__);
#elif defined(Q_CC_GNU)
    return QStringLiteral("GCC %1.%2.%3").arg(__GNUC__).arg(__GNUC_MINOR__).arg(__GNUC_PATCHLEVEL__);
#elif defined(Q_CC_MSVC)
    return QStringLiteral("MSVC %1.%2").arg(_MSC_VER / 100).arg(_MSC_VER % 100);
#else
    return QStringLiteral("an unknown compiler");
#endif
}

QString buildName()
{
#ifdef SOMIUM_BUILD_TYPE
    return QStringLiteral(SOMIUM_BUILD_TYPE);
#else
    return {};
#endif
}

void openFolder(const QString &path)
{
    // A fresh profile has neither folder yet, and a file manager pointed at
    // the parent would not answer the question that opened this window.
    // Creating the folder is harmless; both are Somium's own.
    QDir().mkpath(path);
    if (QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
        return;
    const auto parent = QFileInfo(path).absolutePath();
    if (parent != path)
        QDesktopServices::openUrl(QUrl::fromLocalFile(parent));
}

// A profile path is longer than the window; the label keeps the root and the
// leaf visible, and the full string stays in the tooltip and on Copy.
class PathLabel final : public QLabel
{
public:
    explicit PathLabel(const QString &path, QWidget *parent)
        : QLabel(parent), path_(path)
    {
        setTextFormat(Qt::PlainText);
        setToolTip(path);
        setProperty("role", QStringLiteral("secondary"));
        // The path takes whatever width is left and never asks for more, so a
        // long cache root cannot widen the window.
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QLabel::resizeEvent(event);
        const auto elided = fontMetrics().elidedText(path_, Qt::ElideMiddle, width());
        if (elided != text())
            setText(elided);
    }

    // What the label reports must not follow what it currently shows: the
    // elided text would then become the column's minimum and lock itself.
    QSize sizeHint() const override
    {
        return QSize(metrics::scaled(320, font()), QLabel::sizeHint().height());
    }

    QSize minimumSizeHint() const override
    {
        return QSize(metrics::scaled(120, font()), QLabel::minimumSizeHint().height());
    }

private:
    QString path_;
};

QLabel *heading(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    QFont font = label->font();
    font.setWeight(QFont::DemiBold);
    label->setFont(font);
    return label;
}

QLabel *sentence(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setWordWrap(true);
    label->setTextFormat(Qt::PlainText);
    label->setProperty("role", QStringLiteral("secondary"));
    return label;
}

// One row of the credit list. The version is part of the name where the
// project pins one, because a bug report wants the exact copy that produced
// the behaviour.
struct Component
{
    QString name;
    QString license;
    QString purpose;
    QString url;
};

} // namespace

AboutDialog::AboutDialog(const AboutInfo &info, QWidget *parent)
    : QDialog(parent)
    , info_(info)
{
    setWindowTitle(tr("About Somium"));
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    setSizeGripEnabled(false);

    const auto unit = [this](int base) { return metrics::scaled(base, font()); };
    const QString version = QCoreApplication::applicationVersion().isEmpty()
        ? tr("unknown") : QCoreApplication::applicationVersion();
    const QString build = buildName();
    const QString system = QStringLiteral("%1 · %2")
        .arg(QSysInfo::currentCpuArchitecture(), QSysInfo::prettyProductName());

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    root->addWidget(scroll, 1);

    auto *content = new QWidget(scroll);
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(unit(26), unit(22), unit(26), unit(16));
    layout->setSpacing(unit(14));

    auto *header = new QHBoxLayout;
    header->setSpacing(unit(15));
    auto *icon = new QLabel(content);
    const qreal ratio = devicePixelRatioF();
    const int side = unit(46);
    QPixmap mark = appIcon().pixmap(QSize(side, side), ratio);
    mark.setDevicePixelRatio(ratio);
    icon->setPixmap(mark);
    icon->setFixedSize(side, side);
    header->addWidget(icon, 0, Qt::AlignTop);

    auto *titles = new QVBoxLayout;
    titles->setSpacing(unit(3));
    auto *name = new QLabel(QStringLiteral("Somium"), content);
    QFont nameFont = name->font();
    nameFont.setWeight(QFont::DemiBold);
    nameFont.setPointSizeF(nameFont.pointSizeF() * 1.6);
    name->setFont(nameFont);
    titles->addWidget(name);
    auto *versions = new QLabel(build.isEmpty() ? tr("Version %1").arg(version)
                                                : tr("Version %1 · %2 build").arg(version, build), content);
    versions->setProperty("role", QStringLiteral("secondary"));
    titles->addWidget(versions);
    auto *toolchain = new QLabel(QStringLiteral("Qt %1 · %2 · %3").arg(qVersion(), compilerName(), system), content);
    toolchain->setProperty("role", QStringLiteral("muted"));
    toolchain->setWordWrap(true);
    titles->addWidget(toolchain);
    header->addLayout(titles, 1);
    layout->addLayout(header);

    layout->addWidget(sentence(tr("A local browser and player for large audio collections: audition, tag, "
                                  "index and search without leaving the folder."), content));

    layout->addWidget(heading(info_.portable ? tr("Settings and caches (portable profile)")
                                             : tr("Settings and caches"), content));
    auto *paths = new QGridLayout;
    paths->setHorizontalSpacing(unit(10));
    paths->setVerticalSpacing(unit(7));
    paths->setColumnStretch(1, 1);
    int pathRow = 0;
    const auto addPath = [&](const QString &caption, const QString &path) {
        auto *captionLabel = new QLabel(caption, content);
        captionLabel->setProperty("role", QStringLiteral("secondary"));
        captionLabel->setFixedWidth(captionLabel->sizeHint().width());
        paths->addWidget(captionLabel, pathRow, 0);
        auto *pathLabel = new PathLabel(path, content);
        pathLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        paths->addWidget(pathLabel, pathRow, 1);

        auto *open = new QPushButton(tr("Open"), content);
        open->setProperty("flatAction", true);
        open->setCursor(Qt::PointingHandCursor);
        open->setToolTip(tr("Show %1 in the file manager").arg(QDir::toNativeSeparators(path)));
        connect(open, &QPushButton::clicked, this, [path] { openFolder(path); });
        paths->addWidget(open, pathRow, 2);

        auto *copy = new QPushButton(tr("Copy"), content);
        copy->setProperty("flatAction", true);
        copy->setCursor(Qt::PointingHandCursor);
        copy->setToolTip(tr("Copy %1 to the clipboard").arg(QDir::toNativeSeparators(path)));
        const auto label = copy->text();
        connect(copy, &QPushButton::clicked, this, [copy, path, label] {
            QGuiApplication::clipboard()->setText(path);
            copy->setText(tr("Copied"));
            QTimer::singleShot(1400, copy, [copy, label] { copy->setText(label); });
        });
        paths->addWidget(copy, pathRow, 3);
        ++pathRow;
    };
    addPath(tr("Settings"), info_.settingsPath);
    addPath(tr("Cache"), info_.cachePath);
    layout->addLayout(paths);
    auto *cacheNote = sentence(tr("Deleting the cache is safe: peaks and folder listings come back on the "
                                  "next read, and the index rebuilds on its next scan."), content);
    cacheNote->setProperty("role", QStringLiteral("muted"));
    layout->addWidget(cacheNote);

    layout->addWidget(heading(tr("Built with"), content));
    layout->addWidget(sentence(tr("Somium links these projects without modifying them; each keeps its own "
                                  "license and publishes the full terms. Hover a name for its home page."),
                               content));

    QList<Component> components{
        {QStringLiteral("Qt %1").arg(qVersion()), QStringLiteral("LGPL-3.0"),
         tr("interface, audio devices, playback, database"), QStringLiteral("https://www.qt.io")},
        {QStringLiteral("FFmpeg"), QStringLiteral("LGPL-2.1 or later"),
         tr("decoding, tag reading and WAV writing"), QStringLiteral("https://ffmpeg.org")},
        {QStringLiteral("FluidSynth"), QStringLiteral("LGPL-2.1 or later"),
         tr("MIDI and SoundFont playback"), QStringLiteral("https://www.fluidsynth.org")},
        {QStringLiteral("HarfBuzz 12.3.2"), QStringLiteral("MIT"),
         tr("text shaping for every name on screen"), QStringLiteral("https://harfbuzz.github.io")},
        {QStringLiteral("libebur128 1.2.6"), QStringLiteral("MIT"),
         tr("loudness and true peak"), QStringLiteral("https://github.com/jiixyj/libebur128")},
        {QStringLiteral("Signalsmith Stretch 1.4.0"), QStringLiteral("MIT"),
         tr("time stretching and pitch shifting"),
         QStringLiteral("https://github.com/Signalsmith-Audio/signalsmith-stretch")},
        {QStringLiteral("Signalsmith Linear 0.6.4"), QStringLiteral("MIT"),
         tr("the FFT behind the pitch shifter"),
         QStringLiteral("https://github.com/Signalsmith-Audio/linear")},
        {QStringLiteral("SQLite"), QStringLiteral("Public domain"),
         tr("the search index and the folder cache"), QStringLiteral("https://sqlite.org")},
#ifdef Q_OS_LINUX
        {QStringLiteral("ALSA"), QStringLiteral("LGPL-2.1"),
         tr("direct audio output"), QStringLiteral("https://www.alsa-project.org")},
#ifdef SOMIUM_HAS_PIPEWIRE
        {QStringLiteral("PipeWire"), QStringLiteral("MIT"),
         tr("PipeWire audio output"), QStringLiteral("https://pipewire.org")},
#endif
#ifdef SOMIUM_HAS_JACK
        {QStringLiteral("JACK"), QStringLiteral("LGPL-2.1"),
         tr("JACK audio output"), QStringLiteral("https://jackaudio.org")},
#endif
        {QStringLiteral("XCB"), QStringLiteral("MIT"),
         tr("windows and clipboard access"), QStringLiteral("https://xcb.freedesktop.org")},
#endif
#ifdef SOMIUM_HAS_ASIO
        {QStringLiteral("ASIO SDK"), tr("Steinberg ASIO license"),
         tr("low-latency output through an ASIO driver"), QStringLiteral("https://www.steinberg.net/developers/")},
#endif
    };

    auto *credit = new QGridLayout;
    credit->setHorizontalSpacing(unit(16));
    credit->setVerticalSpacing(unit(6));
    credit->setColumnMinimumWidth(0, unit(178));
    credit->setColumnMinimumWidth(1, unit(112));
    credit->setColumnStretch(2, 1);
    int creditRow = 0;
    for (const auto &component : components) {
        auto *componentName = new QLabel(component.name, content);
        QFont componentFont = componentName->font();
        componentFont.setWeight(QFont::Medium);
        componentName->setFont(componentFont);
        componentName->setToolTip(component.url);
        credit->addWidget(componentName, creditRow, 0);
        auto *license = new QLabel(component.license, content);
        license->setProperty("role", QStringLiteral("muted"));
        credit->addWidget(license, creditRow, 1);
        credit->addWidget(sentence(component.purpose, content), creditRow, 2);
        ++creditRow;
    }
    layout->addLayout(credit);
    layout->addStretch(1);

    scroll->setWidget(content);

    // A bug report wants the whole block in one paste, so the same facts the
    // window lays out are also offered as plain text.
    QStringList lines;
    lines << QStringLiteral("Somium %1%2").arg(version, build.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(build));
    lines << QStringLiteral("Qt %1 · %2 · %3").arg(qVersion(), compilerName(), system);
    lines << tr("Settings: %1").arg(info_.settingsPath);
    lines << tr("Cache: %1").arg(info_.cachePath);
    lines << QString();
    lines << tr("Built with");
    for (const auto &component : std::as_const(components))
        lines << QStringLiteral("%1 — %2 — %3").arg(component.name, component.license, component.purpose);
    details_ = lines.join(u'\n');

    auto *footer = new QHBoxLayout;
    footer->setContentsMargins(unit(26), unit(12), unit(26), unit(16));
    auto *copyDetails = new QPushButton(tr("Copy Details"), this);
    const auto copyLabel = copyDetails->text();
    connect(copyDetails, &QPushButton::clicked, this, [this, copyDetails, copyLabel] {
        QGuiApplication::clipboard()->setText(details_);
        copyDetails->setText(tr("Copied"));
        QTimer::singleShot(1400, copyDetails, [copyDetails, copyLabel] { copyDetails->setText(copyLabel); });
    });
    footer->addWidget(copyDetails);
    footer->addStretch(1);
    auto *close = new QPushButton(tr("Close"), this);
    close->setDefault(true);
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    footer->addWidget(close);
    root->addLayout(footer);

    setMinimumWidth(unit(620));
    resize(unit(660), unit(640));
}

} // namespace somium
