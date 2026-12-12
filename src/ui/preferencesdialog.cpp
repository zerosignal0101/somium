#include "ui/preferencesdialog.h"

#include "audio/devices.h"
#include "metadata/export.h"
#include "platform/globalshortcut.h"
#include "ui/metrics.h"
#include "ui/typography.h"

#include <QAbstractItemModel>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHash>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QPainter>
#include <QPalette>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSet>
#include <QSignalBlocker>
#include <QStyle>
#include <QTableWidget>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <numeric>

namespace somium {
namespace {

// The preference pages are built by free functions, so they translate through
// a class that declares the context lupdate records the messages under.
struct PreferencesText {
    Q_DECLARE_TR_FUNCTIONS(Preferences)
};

void selectData(QComboBox &box, const QVariant &value)
{
    const auto index = box.findData(value);
    if (index >= 0)
        box.setCurrentIndex(index);
}

QComboBox *fontControl(QWidget *parent, const QStringList &fonts, const QString &selection,
                       const QString &defaultLabel)
{
    auto *control = new QComboBox(parent);
    if (!defaultLabel.isEmpty())
        control->addItem(defaultLabel, QString{});
    if (!selection.isEmpty() && !fonts.contains(selection))
        control->addItem(selection, selection);
    for (const auto &family : fonts)
        control->addItem(family, family);
    control->setMaxVisibleItems(18);
    selectData(*control, selection);
    return control;
}

void addEncodingChoices(QComboBox &box)
{
    box.addItem(PreferencesText::tr("Automatic"), static_cast<int>(TagEncoding::Automatic));
    box.addItem(PreferencesText::tr("GBK"), static_cast<int>(TagEncoding::Gbk));
    box.addItem(PreferencesText::tr("Shift-JIS"), static_cast<int>(TagEncoding::ShiftJis));
    box.addItem(PreferencesText::tr("Latin-1"), static_cast<int>(TagEncoding::Latin1));
}

// A sample of the file table drawn with the settings above it. It exists so a
// font or density change can be judged in place instead of by saving, closing
// the dialog, and reading the real table; the numerals share the numeric face
// the table uses, and the CJK row goes through the same locale shaping.
class TypographyPreview final : public QWidget
{
public:
    explicit TypographyPreview(QWidget *parent)
        : QWidget(parent)
        , typography_(font())
    {
        setProperty("surface", QStringLiteral("secondary"));
        setAccessibleName(PreferencesText::tr("Typography preview"));
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    void setSettings(const TypographyPreferences &settings)
    {
        typography_.apply(settings);
        const int row = typography_.rowHeight(typography_.uiFont());
        setFixedHeight(row * 4 + 20);
        updateGeometry();
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        const auto &ui = typography_.uiFont();
        const auto &numeric = typography_.numericFont();
        const QRect area = rect().adjusted(12, 10, -12, -10);
        const int row = typography_.rowHeight(ui);
        if (area.width() <= 0 || area.height() < row * 4)
            return;

        painter.setPen(palette().color(QPalette::Mid));
        painter.drawLine(area.left(), area.top() + row, area.right(), area.top() + row);

        const std::array widths{0.44, 0.14, 0.16, 0.26};
        const auto cell = [&](int column) {
            int left = area.left();
            for (int index = 0; index < column; ++index)
                left += int(area.width() * widths[index]);
            return QRect(left + 4, 0, int(area.width() * widths[column]) - 8, row);
        };

        painter.setPen(palette().color(QPalette::PlaceholderText));
        const QStringList headers{PreferencesText::tr("Name"), PreferencesText::tr("Duration"),
                                  PreferencesText::tr("Rate"), PreferencesText::tr("Description")};
        for (int column = 0; column < 4; ++column) {
            auto box = cell(column);
            box.moveTop(area.top());
            painter.setFont(ui);
            typography_.drawLocalized(painter, box, headers.at(column), ui, Qt::AlignLeft | Qt::AlignVCenter);
        }

        const QList<std::array<QString, 4>> rows{{
            {QStringLiteral("harbour-bell-01.wav"), QStringLiteral("00:00:12.480"),
             QStringLiteral("48 000 Hz"), QStringLiteral("Stereo · 24-bit · near")},
            {QStringLiteral("fog-horn_长尾.wav"), QStringLiteral("00:01:04.000"),
             QStringLiteral("96 000 Hz"), QStringLiteral("Waterfront · distant take")},
            {QStringLiteral("骨直关刃 かな 카나"), QStringLiteral("00:00:03.210"),
             QStringLiteral("44 100 Hz"), QStringLiteral("CJK glyphs · locale shaping")},
        }};
        painter.setPen(palette().color(QPalette::Text));
        for (int line = 0; line < int(rows.size()); ++line) {
            const auto &values = rows.at(line);
            for (int column = 0; column < 4; ++column) {
                auto box = cell(column);
                box.moveTop(area.top() + row * (line + 1));
                painter.setFont(column == 1 || column == 2 ? numeric : ui);
                typography_.drawLocalized(painter, box, values.at(column),
                                          column == 1 || column == 2 ? numeric : ui,
                                          Qt::AlignLeft | Qt::AlignVCenter);
            }
        }
    }

private:
    Typography typography_;
};

constexpr auto batchFormats = {MetadataFormat::Tsv, MetadataFormat::Csv, MetadataFormat::Json, MetadataFormat::Markdown};

std::optional<MetadataExportPreset> editMetadataPreset(QWidget *parent, MetadataExportPreset preset,
                                                        const QList<MetadataExportPreset> &existing, int editing)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(PreferencesText::tr("Metadata Export Preset"));
    auto *form = new QFormLayout(&dialog);
    auto *name = new QLineEdit(preset.name, &dialog);
    name->setMaxLength(100);
    auto *format = new QComboBox(&dialog);
    for (const auto choice : batchFormats)
        format->addItem(metadataFormatName(choice), static_cast<int>(choice));
    format->addItem(metadataFormatName(MetadataFormat::Template), static_cast<int>(MetadataFormat::Template));
    selectData(*format, static_cast<int>(preset.format));
    auto *fields = new QLineEdit(preset.fields.join(QStringLiteral(", ")), &dialog);
    fields->setPlaceholderText(PreferencesText::tr("Use visible columns"));
    fields->setToolTip(PreferencesText::tr("Enter comma-separated metadata keys in output order, such as "
                                           "file_name, hz, description, full_path."));
    auto *pattern = new QPlainTextEdit(preset.pattern, &dialog);
    pattern->setPlaceholderText(PreferencesText::tr("{file_name} | {hz} Hz | {duration} s | {description} | {full_path}"));
    auto *error = new QLabel(&dialog);
    error->setTextFormat(Qt::PlainText);
    error->setWordWrap(true);
    form->addRow(PreferencesText::tr("&Name"), name);
    form->addRow(PreferencesText::tr("&Format"), format);
    form->addRow(PreferencesText::tr("&Field keys"), fields);
    form->addRow(PreferencesText::tr("&Template"), pattern);
    form->addRow(error);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);

    const auto showFormat = [form, format, fields, pattern] {
        const bool custom = format->currentData().toInt() == static_cast<int>(MetadataFormat::Template);
        form->setRowVisible(fields, !custom);
        form->setRowVisible(pattern, custom);
    };
    QObject::connect(format, &QComboBox::currentIndexChanged, &dialog, showFormat);
    showFormat();
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        preset.name = name->text().trimmed();
        if (preset.name.isEmpty()) {
            error->setText(PreferencesText::tr("Enter a preset name."));
            return;
        }
        for (int index = 0; index < existing.size(); ++index) {
            if (index != editing && preset.name.compare(existing[index].name, Qt::CaseInsensitive) == 0) {
                error->setText(PreferencesText::tr("Choose a unique preset name."));
                return;
            }
        }
        preset.format = static_cast<MetadataFormat>(format->currentData().toInt());
        preset.pattern.clear();
        preset.fields.clear();
        if (preset.format == MetadataFormat::Template) {
            preset.pattern = pattern->toPlainText();
            const auto invalid = validateMetadataTemplate(preset.pattern);
            if (!invalid.isEmpty()) {
                error->setText(invalid);
                return;
            }
        } else {
            for (const auto &field : fields->text().split(u',')) {
                const auto key = metadataTagKey(field);
                if (!key.isEmpty() && !preset.fields.contains(key))
                    preset.fields.append(key);
            }
            if (preset.fields.size() > 64 || std::any_of(preset.fields.cbegin(), preset.fields.cend(),
                                                        [](const QString &key) { return key.size() > 100; })) {
                error->setText(PreferencesText::tr("Enter up to 64 field keys of at most 100 characters each."));
                return;
            }
        }
        dialog.accept();
    });
    dialog.resize(520, 230);
    return dialog.exec() == QDialog::Accepted ? std::make_optional(std::move(preset)) : std::nullopt;
}

void editMetadataPresets(QWidget *parent, Preferences &preferences)
{
    auto presets = preferences.metadataExportPresets;
    QDialog dialog(parent);
    dialog.setWindowTitle(PreferencesText::tr("Metadata Export Presets"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *list = new QListWidget(&dialog);
    list->setAccessibleName(PreferencesText::tr("Saved metadata presets"));
    layout->addWidget(list);
    auto *actions = new QHBoxLayout;
    auto *add = new QPushButton(PreferencesText::tr("Add…"), &dialog);
    auto *edit = new QPushButton(PreferencesText::tr("Edit…"), &dialog);
    auto *remove = new QPushButton(PreferencesText::tr("Remove"), &dialog);
    for (auto *button : {add, edit, remove})
        actions->addWidget(button);
    actions->addStretch();
    layout->addLayout(actions);
    auto *options = new QFormLayout;
    auto *quickCopy = new QComboBox(&dialog);
    options->addRow(PreferencesText::tr("&Quick copy"), quickCopy);
    layout->addLayout(options);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);

    const auto refresh = [&](int selected, const QVariant &choice) {
        list->clear();
        quickCopy->clear();
        for (const auto format : batchFormats)
            quickCopy->addItem(PreferencesText::tr("Visible Columns (%1)").arg(metadataFormatName(format)),
                               static_cast<int>(format));
        for (const auto &preset : presets) {
            list->addItem(PreferencesText::tr("%1 (%2)").arg(preset.name, metadataFormatName(preset.format)));
            quickCopy->addItem(preset.name, preset.name);
        }
        selectData(*quickCopy, choice);
        list->setCurrentRow(selected < presets.size() ? selected : presets.size() - 1);
        add->setEnabled(presets.size() < 100);
    };
    QObject::connect(list, &QListWidget::currentRowChanged, &dialog, [edit, remove](int row) {
        edit->setEnabled(row >= 0);
        remove->setEnabled(row >= 0);
    });
    edit->setEnabled(false);
    remove->setEnabled(false);
    refresh(0, preferences.metadataCopyPreset.isEmpty() ? QVariant(static_cast<int>(preferences.metadataCopyFormat))
                                                       : QVariant(preferences.metadataCopyPreset));
    QObject::connect(add, &QPushButton::clicked, &dialog, [&] {
        const auto preset = editMetadataPreset(&dialog, {}, presets, -1);
        if (preset) {
            presets.append(*preset);
            refresh(presets.size() - 1, quickCopy->currentData());
        }
    });
    const auto editSelected = [&] {
        const int row = list->currentRow();
        if (row < 0)
            return;
        const auto originalName = presets.at(row).name;
        const auto preset = editMetadataPreset(&dialog, presets.at(row), presets, row);
        if (preset) {
            const auto choice = quickCopy->currentData();
            presets[row] = *preset;
            const bool renamingDefault = choice.metaType().id() == QMetaType::QString && choice.toString() == originalName;
            refresh(row, renamingDefault ? QVariant(preset->name) : choice);
        }
    };
    QObject::connect(edit, &QPushButton::clicked, &dialog, editSelected);
    QObject::connect(list, &QListWidget::itemDoubleClicked, &dialog, editSelected);
    QObject::connect(remove, &QPushButton::clicked, &dialog, [&] {
        const int row = list->currentRow();
        if (row >= 0) {
            presets.removeAt(row);
            refresh(row, quickCopy->currentData());
        }
    });
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    dialog.resize(460, 300);
    if (dialog.exec() != QDialog::Accepted)
        return;
    preferences.metadataExportPresets = std::move(presets);
    const auto choice = quickCopy->currentData();
    if (choice.metaType().id() == QMetaType::QString) {
        preferences.metadataCopyPreset = choice.toString();
    } else {
        preferences.metadataCopyPreset.clear();
        preferences.metadataCopyFormat = static_cast<MetadataFormat>(choice.toInt());
    }
}

} // namespace

std::optional<Preferences> editPreferences(QWidget *parent, Preferences preferences, const QString &directory,
                                            const QList<ShortcutBinding> &bindings, PreferencesPage page,
                                            const std::function<bool(const Preferences &)> &apply)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(PreferencesText::tr("Somium Preferences"));
    dialog.setFont(parent->font());
    // The shortcut table and the path aliases both need room to be scannable;
    // the tab widget grows with the largest page, and the initial size follows
    // the interface font so a large-type dialog does not open pre-clipped.
    dialog.resize(metrics::scaled(820, dialog.font()), metrics::scaled(620, dialog.font()));
    auto *layout = new QVBoxLayout(&dialog);
    auto *tabs = new QTabWidget(&dialog);
    layout->addWidget(tabs);

    auto *fontsPage = new QWidget(tabs);
    auto *fontSettings = new QFormLayout(fontsPage);
    auto installed = QFontDatabase::families();
    installed.removeIf([](const QString &family) { return QFontDatabase::isPrivateFamily(family); });

    const auto &saved = preferences.typography;
    auto *family = fontControl(fontsPage, installed, saved.family, PreferencesText::tr("System UI font"));
    auto *numeric = fontControl(fontsPage, installed, saved.numericFamily, PreferencesText::tr("Automatic tabular font"));
    auto *weight = new QComboBox(fontsPage);
    weight->addItem(PreferencesText::tr("System"), 0);
    weight->addItem(PreferencesText::tr("Thin"), QFont::Thin);
    weight->addItem(PreferencesText::tr("Extra Light"), QFont::ExtraLight);
    weight->addItem(PreferencesText::tr("Light"), QFont::Light);
    weight->addItem(PreferencesText::tr("Normal"), QFont::Normal);
    weight->addItem(PreferencesText::tr("Medium"), QFont::Medium);
    weight->addItem(PreferencesText::tr("Demi Bold"), QFont::DemiBold);
    weight->addItem(PreferencesText::tr("Bold"), QFont::Bold);
    weight->addItem(PreferencesText::tr("Extra Bold"), QFont::ExtraBold);
    weight->addItem(PreferencesText::tr("Black"), QFont::Black);
    selectData(*weight, saved.weight);

    auto *size = new QDoubleSpinBox(fontsPage);
    size->setRange(5.5, 64);
    size->setDecimals(1);
    size->setSingleStep(0.5);
    size->setSuffix(PreferencesText::tr(" pt"));
    size->setSpecialValueText(PreferencesText::tr("System"));
    size->setValue(saved.pointSize > 0 ? saved.pointSize : size->minimum());

    auto *density = new QComboBox(fontsPage);
    density->addItem(PreferencesText::tr("Compact"), static_cast<int>(Density::Compact));
    density->addItem(PreferencesText::tr("Standard"), static_cast<int>(Density::Standard));
    density->addItem(PreferencesText::tr("Comfortable"), static_cast<int>(Density::Comfortable));
    selectData(*density, static_cast<int>(saved.density));

    auto *language = new QComboBox(fontsPage);
    language->addItem(PreferencesText::tr("System language"), static_cast<int>(CjkLanguage::System));
    language->addItem(PreferencesText::tr("Simplified Chinese"), static_cast<int>(CjkLanguage::SimplifiedChinese));
    language->addItem(PreferencesText::tr("Traditional Chinese"), static_cast<int>(CjkLanguage::TraditionalChinese));
    language->addItem(PreferencesText::tr("Japanese"), static_cast<int>(CjkLanguage::Japanese));
    language->addItem(PreferencesText::tr("Korean"), static_cast<int>(CjkLanguage::Korean));
    selectData(*language, static_cast<int>(saved.cjkLanguage));

    auto *interfaceLanguage = new QComboBox(fontsPage);
    interfaceLanguage->addItem(PreferencesText::tr("Follow system"), QStringLiteral("system"));
    interfaceLanguage->addItem(QStringLiteral("English"), QStringLiteral("en"));
    interfaceLanguage->addItem(QStringLiteral("Deutsch"), QStringLiteral("de"));
    interfaceLanguage->addItem(QStringLiteral("Español"), QStringLiteral("es"));
    interfaceLanguage->addItem(QStringLiteral("Français"), QStringLiteral("fr"));
    interfaceLanguage->addItem(QStringLiteral("日本語"), QStringLiteral("ja"));
    interfaceLanguage->addItem(QStringLiteral("Русский"), QStringLiteral("ru"));
    interfaceLanguage->addItem(QStringLiteral("简体中文"), QStringLiteral("zh_CN"));
    interfaceLanguage->addItem(QStringLiteral("繁體中文"), QStringLiteral("zh_TW"));
    interfaceLanguage->setToolTip(PreferencesText::tr("Catalogues ship with the build. Windows opened after the change use the new "
                                     "language; restart Somium to relabel the main window."));
    selectData(*interfaceLanguage, preferences.language);

    auto *fallback = new QListWidget(fontsPage);
    fallback->setDragDropMode(QAbstractItemView::InternalMove);
    fallback->setAccessibleName(PreferencesText::tr("Font fallback order"));
    fallback->addItems(saved.fallbackFamilies);
    auto *addFamily = fontControl(fontsPage, installed, {}, {});
    addFamily->setAccessibleName(PreferencesText::tr("Fallback font to add"));
    auto *add = new QPushButton(PreferencesText::tr("Add"), fontsPage);
    auto *remove = new QPushButton(PreferencesText::tr("Remove"), fontsPage);
    auto *up = new QPushButton(PreferencesText::tr("Move Up"), fontsPage);
    auto *down = new QPushButton(PreferencesText::tr("Move Down"), fontsPage);
    auto *verbs = new QHBoxLayout;
    verbs->addWidget(addFamily, 1);
    for (auto *button : {add, remove, up, down})
        verbs->addWidget(button);
    QObject::connect(add, &QPushButton::clicked, fallback, [fallback, addFamily] {
        const auto candidate = addFamily->currentData().toString();
        if (!candidate.isEmpty() && fallback->findItems(candidate, Qt::MatchFixedString).isEmpty()) {
            fallback->addItem(candidate);
            fallback->setCurrentRow(fallback->count() - 1);
        }
    });
    QObject::connect(remove, &QPushButton::clicked, fallback, [fallback] {
        delete fallback->takeItem(fallback->currentRow());
    });
    const auto move = [fallback](int delta) {
        const int row = fallback->currentRow();
        const int next = row + delta;
        if (row >= 0 && next >= 0 && next < fallback->count()) {
            fallback->insertItem(next, fallback->takeItem(row));
            fallback->setCurrentRow(next);
        }
    };
    QObject::connect(up, &QPushButton::clicked, fallback, [move] { move(-1); });
    QObject::connect(down, &QPushButton::clicked, fallback, [move] { move(1); });

    fontSettings->addRow(PreferencesText::tr("UI font"), family);
    fontSettings->addRow(PreferencesText::tr("Weight"), weight);
    fontSettings->addRow(PreferencesText::tr("Size"), size);
    fontSettings->addRow(PreferencesText::tr("Row density"), density);
    fontSettings->addRow(PreferencesText::tr("Numeric font"), numeric);
    fontSettings->addRow(PreferencesText::tr("CJK glyphs"), language);
    fontSettings->addRow(PreferencesText::tr("Interface language"), interfaceLanguage);
    fontSettings->addRow(PreferencesText::tr("Font fallback order"), fallback);
    fontSettings->addRow(verbs);
    auto *preview = new TypographyPreview(fontsPage);
    fontSettings->addRow(PreferencesText::tr("Preview"), preview);
    const int fontsTab = tabs->addTab(fontsPage, PreferencesText::tr("Typography"));

    auto *metadataPage = new QWidget(tabs);
    auto *metadataSettings = new QFormLayout(metadataPage);
    auto *globalEncoding = new QComboBox(metadataPage);
    addEncodingChoices(*globalEncoding);
    selectData(*globalEncoding, static_cast<int>(preferences.tagEncoding));
    auto *folderEncoding = new QComboBox(metadataPage);
    folderEncoding->addItem(PreferencesText::tr("Use global setting"), -1);
    addEncodingChoices(*folderEncoding);
    if (preferences.folderEncodings.contains(directory))
        selectData(*folderEncoding, static_cast<int>(preferences.folderEncodings.value(directory)));
    auto *path = new QLabel(directory, metadataPage);
    path->setTextFormat(Qt::PlainText);
    path->setWordWrap(true);
    path->setTextInteractionFlags(Qt::TextSelectableByMouse);
    metadataSettings->addRow(PreferencesText::tr("Global fallback"), globalEncoding);
    metadataSettings->addRow(PreferencesText::tr("Current folder"), path);
    metadataSettings->addRow(PreferencesText::tr("Folder fallback"), folderEncoding);
    auto *metadataPresets = new QPushButton(PreferencesText::tr("Metadata Export Presets…"), metadataPage);
    metadataSettings->addRow(metadataPresets);
    QObject::connect(metadataPresets, &QPushButton::clicked, metadataPage, [&] { editMetadataPresets(&dialog, preferences); });
    const int metadataTab = tabs->addTab(metadataPage, PreferencesText::tr("Metadata"));

    auto *playbackPage = new QWidget(tabs);
    auto *playbackSettings = new QFormLayout(playbackPage);
#if defined(Q_OS_LINUX) || defined(Q_OS_WIN)
    auto *backend = new QComboBox(playbackPage);
    backend->addItem(PreferencesText::tr("Automatic"), static_cast<int>(AudioBackend::Automatic));
#ifdef Q_OS_WIN
    backend->addItem(PreferencesText::tr("WASAPI shared"), static_cast<int>(AudioBackend::WasapiShared));
    backend->addItem(PreferencesText::tr("WASAPI exclusive"), static_cast<int>(AudioBackend::WasapiExclusive));
    backend->addItem(QStringLiteral("DirectSound"), static_cast<int>(AudioBackend::DirectSound));
#ifdef SOMIUM_HAS_ASIO
    backend->addItem(QStringLiteral("ASIO"), static_cast<int>(AudioBackend::Asio));
#endif
#else
#ifdef SOMIUM_HAS_PIPEWIRE
    backend->addItem(QStringLiteral("PipeWire"), static_cast<int>(AudioBackend::PipeWire));
#endif
    backend->addItem(PreferencesText::tr("ALSA (direct)"), static_cast<int>(AudioBackend::Alsa));
#ifdef SOMIUM_HAS_JACK
    backend->addItem(QStringLiteral("JACK"), static_cast<int>(AudioBackend::Jack));
#endif
#endif
    backend->addItem(QStringLiteral("Qt Multimedia"), static_cast<int>(AudioBackend::Qt));
    selectData(*backend, static_cast<int>(preferences.audioOutput.backend));
    playbackSettings->addRow(PreferencesText::tr("Audio backend"), backend);

    // One row covers every backend: the module names its own devices, and its
    // first entry is whatever an empty choice opens. Enumeration can open a
    // client (PipeWire, JACK) and take a moment, so the list waits until the
    // reader actually looks at this page and this backend.
    auto *outputDevice = new QComboBox(playbackPage);
    outputDevice->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    outputDevice->setMinimumContentsLength(28);
    playbackSettings->addRow(PreferencesText::tr("Output device"), outputDevice);
    QHash<int, QList<AudioDevice>> deviceLists;
    QSet<int> listedBackends;
    const auto fillDevices = [&, outputDevice] {
        const int chosen = backend->currentData().toInt();
        const QSignalBlocker block(outputDevice);
        outputDevice->clear();
        outputDevice->setEditable(chosen == static_cast<int>(AudioBackend::Alsa));
        outputDevice->setInsertPolicy(QComboBox::NoInsert);
        if (!deviceLists.contains(chosen))
            deviceLists.insert(chosen, listOutputDevices(static_cast<AudioBackend>(chosen)));
        // A module that could not answer leaves the saved name alone.
        if (!deviceLists.value(chosen).isEmpty())
            listedBackends.insert(chosen);
        const auto saved = preferences.audioOutput.device(static_cast<AudioBackend>(chosen));
        for (const auto &device : deviceLists.value(chosen))
            outputDevice->addItem(device.label, device.id);
        if (!saved.isEmpty() && outputDevice->findData(saved) < 0)
            outputDevice->addItem(PreferencesText::tr("%1 (unavailable)").arg(saved), saved);
        selectData(*outputDevice, saved);
        if (outputDevice->currentIndex() < 0)
            outputDevice->setCurrentIndex(0);
    };
    const auto showOutputDevice = [&, playbackSettings] {
        const bool listed = backend->currentData().toInt() != static_cast<int>(AudioBackend::Automatic);
        playbackSettings->setRowVisible(outputDevice, listed);
        if (listed && !deviceLists.contains(backend->currentData().toInt()))
            fillDevices();
    };
    playbackSettings->setRowVisible(outputDevice, backend->currentData().toInt() != static_cast<int>(AudioBackend::Automatic));
    QObject::connect(backend, &QComboBox::currentIndexChanged, playbackPage, showOutputDevice);
    QObject::connect(tabs, &QTabWidget::currentChanged, playbackPage, [&](int index) {
        if (tabs->widget(index) == playbackPage)
            showOutputDevice();
    });
    if (page == PreferencesPage::Playback)
        showOutputDevice();
#endif
    auto *soundFont = new QLabel(playbackPage);
    soundFont->setTextFormat(Qt::PlainText);
    soundFont->setWordWrap(true);
    soundFont->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto *chooseSoundFont = new QPushButton(PreferencesText::tr("Choose SoundFont…"), playbackPage);
    auto *resetSoundFont = new QPushButton(PreferencesText::tr("Use Default"), playbackPage);
    auto *soundFontButtons = new QHBoxLayout;
    soundFontButtons->addWidget(chooseSoundFont);
    soundFontButtons->addWidget(resetSoundFont);
    const auto showSoundFont = [&] {
        soundFont->setText(preferences.midiSoundFont.isEmpty() ? PreferencesText::tr("Automatic") : preferences.midiSoundFont);
        resetSoundFont->setEnabled(!preferences.midiSoundFont.isEmpty());
    };
    showSoundFont();
    QObject::connect(chooseSoundFont, &QPushButton::clicked, playbackPage, [&] {
        const auto selected = QFileDialog::getOpenFileName(&dialog, PreferencesText::tr("Choose MIDI SoundFont"),
            preferences.midiSoundFont.isEmpty() ? directory : preferences.midiSoundFont,
            PreferencesText::tr("SoundFont files (*.sf2)"));
        if (!selected.isEmpty()) {
            preferences.midiSoundFont = selected;
            showSoundFont();
        }
    });
    QObject::connect(resetSoundFont, &QPushButton::clicked, playbackPage, [&] {
        preferences.midiSoundFont.clear();
        showSoundFont();
    });
    playbackSettings->addRow(PreferencesText::tr("MIDI SoundFont"), soundFont);
    playbackSettings->addRow(soundFontButtons);
    const int playbackTab = tabs->addTab(playbackPage, PreferencesText::tr("Playback"));

    auto *shortcutPage = new QWidget(tabs);
    auto *shortcutLayout = new QVBoxLayout(shortcutPage);
    auto *shortcutFilter = new QLineEdit(shortcutPage);
    shortcutFilter->setPlaceholderText(PreferencesText::tr("Search commands or shortcuts"));
    shortcutFilter->setClearButtonEnabled(true);
    shortcutFilter->setAccessibleName(PreferencesText::tr("Search shortcuts"));
    shortcutLayout->addWidget(shortcutFilter);

    // Order rows by command name so the whole list can be scanned at once; the
    // filter above then narrows it by command, assigned keys or default keys.
    QVector<qsizetype> order(bindings.size());
    std::iota(order.begin(), order.end(), qsizetype{0});
    std::stable_sort(order.begin(), order.end(), [&bindings](qsizetype left, qsizetype right) {
        return QString::localeAwareCompare(bindings.at(left).label, bindings.at(right).label) < 0;
    });

    auto *shortcutTable = new QTableWidget(int(order.size()), 3, shortcutPage);
    shortcutTable->setAccessibleName(PreferencesText::tr("Keyboard shortcuts"));
    shortcutTable->setHorizontalHeaderLabels(
        {PreferencesText::tr("Command"), PreferencesText::tr("Shortcut"), PreferencesText::tr("Default")});
    for (int column = 0; column < 3; ++column)
        shortcutTable->horizontalHeaderItem(column)->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    shortcutTable->horizontalHeaderItem(2)->setToolTip(PreferencesText::tr("The keys used while a command is not customized."));
    shortcutTable->verticalHeader()->hide();
    shortcutTable->setShowGrid(false);
    shortcutTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    shortcutTable->setSelectionMode(QAbstractItemView::SingleSelection);
    shortcutTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    shortcutTable->setTextElideMode(Qt::ElideRight);
    shortcutTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    // Let the editor and the default-keys column measure their own contents:
    // fixed 208/132 px columns cut off key chords once the font grew.
    shortcutTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    shortcutTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    shortcutTable->setMinimumHeight(metrics::scaled(240, shortcutTable->font()));

    const auto defaultText = [](const ShortcutBinding &binding) {
        QStringList labels;
        for (const auto &key : binding.defaults)
            labels.append(key.toString(QKeySequence::NativeText));
        return labels.isEmpty() ? PreferencesText::tr("Unassigned") : labels.join(QStringLiteral(", "));
    };
    QVector<QKeySequenceEdit *> editors(bindings.size());
    QHash<const QWidget *, int> editorRow;
    for (int row = 0; row < int(order.size()); ++row) {
        const qsizetype index = order.at(row);
        const auto &binding = bindings.at(index);
        auto *name = new QTableWidgetItem(binding.label);
        name->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        shortcutTable->setItem(row, 0, name);
        auto *fallback = new QTableWidgetItem(defaultText(binding));
        fallback->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        fallback->setForeground(shortcutTable->palette().color(QPalette::PlaceholderText));
        shortcutTable->setItem(row, 2, fallback);

        auto *editor = new QKeySequenceEdit(shortcutTable);
        editor->setMaximumSequenceLength(1);
        editor->setClearButtonEnabled(true);
        editor->setKeySequence(shortcutKeys(binding, preferences.shortcuts).value(0));
        editor->setToolTip(PreferencesText::tr("Press the keys to use. Clear the field to leave %1 unassigned.").arg(binding.label));
        shortcutTable->setCellWidget(row, 1, editor);
        editors[index] = editor;
        editorRow.insert(editor, row);
    }
    shortcutTable->verticalHeader()->setDefaultSectionSize(
        editors.isEmpty() ? 30 : qMax(24, editors.constFirst()->sizeHint().height()));
    shortcutLayout->addWidget(shortcutTable, 1);

    auto *shortcutActions = new QHBoxLayout;
    auto *restore = new QPushButton(PreferencesText::tr("Restore Default"), shortcutPage);
    restore->setEnabled(false);
    shortcutActions->addWidget(restore);
    shortcutActions->addStretch();
    shortcutLayout->addLayout(shortcutActions);

    auto *globalSettings = new QFormLayout;
    auto *recall = new QKeySequenceEdit(shortcutPage);
    recall->setMaximumSequenceLength(1);
    recall->setClearButtonEnabled(true);
    recall->setKeySequence(QKeySequence::fromString(preferences.recallShortcut, QKeySequence::PortableText));
    recall->setEnabled(GlobalShortcut::supported());
    globalSettings->addRow(PreferencesText::tr("Global recall"), recall);
    shortcutLayout->addLayout(globalSettings);
    if (!recall->isEnabled() || QGuiApplication::platformName().startsWith(u"wayland")) {
        auto *desktop = new QLabel(PreferencesText::tr("Configure Somium --toggle in your desktop keyboard settings."), shortcutPage);
        desktop->setProperty("role", QStringLiteral("muted"));
        desktop->setWordWrap(true);
        shortcutLayout->addWidget(desktop);
    }
    const int shortcutsTab = tabs->addTab(shortcutPage, PreferencesText::tr("Shortcuts"));

    // Everything that used to live only behind View, Playback, Selection, the
    // status-bar scan menu and the file menu is collected here as well, so the
    // reader can find a setting without knowing which surface happens to own
    // it. The menus keep their one-click items and link back to this page.
    auto *workspacePage = new QWidget(tabs);
    auto *workspaceLayout = new QVBoxLayout(workspacePage);
    auto *windowBox = new QGroupBox(PreferencesText::tr("Window"), workspacePage);
    auto *windowForm = new QFormLayout(windowBox);
    auto *borderless = new QCheckBox(PreferencesText::tr("Borderless window"), windowBox);
    borderless->setToolTip(PreferencesText::tr("Hide the platform title bar and draw the frame edge and resize handles instead."));
    auto *keepInTray = new QCheckBox(PreferencesText::tr("Keep running in the tray"), windowBox);
    keepInTray->setToolTip(PreferencesText::tr("Closing the window hides it; Quit Completely ends the process."));
    auto *escapeHides = new QCheckBox(PreferencesText::tr("Escape hides the window"), windowBox);
    auto *motion = new QComboBox(windowBox);
    for (const auto &[setting, label] : {std::pair{MotionSetting::System, PreferencesText::tr("Follow system")},
            std::pair{MotionSetting::Reduced, PreferencesText::tr("Reduced")},
            std::pair{MotionSetting::Full, PreferencesText::tr("Full")}})
        motion->addItem(label, static_cast<int>(setting));
    motion->setToolTip(PreferencesText::tr("Reduced stops the meter decay and moves the playhead in coarse steps instead of every frame."));
    selectData(*motion, static_cast<int>(preferences.motion));
    windowForm->addRow(borderless);
    windowForm->addRow(keepInTray);
    windowForm->addRow(escapeHides);
    windowForm->addRow(PreferencesText::tr("Motion"), motion);
    workspaceLayout->addWidget(windowBox);

    auto *layoutBox = new QGroupBox(PreferencesText::tr("Layout"), workspacePage);
    auto *layoutForm = new QFormLayout(layoutBox);
    auto *foldersSidebar = new QCheckBox(PreferencesText::tr("Folders sidebar"), layoutBox);
    auto *separateChannels = new QCheckBox(PreferencesText::tr("Separate waveform channels"), layoutBox);
    layoutForm->addRow(foldersSidebar);
    layoutForm->addRow(separateChannels);
    workspaceLayout->addWidget(layoutBox);

    auto *browsingBox = new QGroupBox(PreferencesText::tr("Browsing and playback"), workspacePage);
    auto *browsingForm = new QFormLayout(browsingBox);
    auto *scanMode = new QComboBox(browsingBox);
    scanMode->addItem(PreferencesText::tr("Detail"), static_cast<int>(FolderScanMode::Detail));
    scanMode->addItem(PreferencesText::tr("Cache"), static_cast<int>(FolderScanMode::Cache));
    scanMode->addItem(PreferencesText::tr("Bullet"), static_cast<int>(FolderScanMode::Bullet));
    scanMode->setToolTip(PreferencesText::tr("Detail reads tags as rows appear, Cache reuses the folder snapshot, Bullet defers metadata."));
    selectData(*scanMode, static_cast<int>(preferences.folderScanMode));
    auto *throttle = new QCheckBox(PreferencesText::tr("Throttle background scans"), browsingBox);
    auto *doubleClick = new QCheckBox(PreferencesText::tr("Double-click auditions"), browsingBox);
    doubleClick->setToolTip(PreferencesText::tr("When off, a double-click only selects; playback starts from the transport or the keyboard."));
    auto *keepPosition = new QCheckBox(PreferencesText::tr("Keep position when switching files"), browsingBox);
    auto *afterTrack = new QComboBox(browsingBox);
    for (const auto &[mode, label] : {std::pair{PlaybackMode::PlayOne, PreferencesText::tr("Stop")},
            std::pair{PlaybackMode::Sequential, PreferencesText::tr("Play Next")},
            std::pair{PlaybackMode::RepeatList, PreferencesText::tr("Repeat List")},
            std::pair{PlaybackMode::Shuffle, PreferencesText::tr("Shuffle")}})
        afterTrack->addItem(label, static_cast<int>(mode));
    selectData(*afterTrack, static_cast<int>(preferences.playbackMode));
    auto *snap = new QComboBox(browsingBox);
    for (const auto &[mode, label] : {std::pair{WaveformSnap::Off, PreferencesText::tr("Off")},
            std::pair{WaveformSnap::ZeroCrossing, PreferencesText::tr("Zero Crossing")},
            std::pair{WaveformSnap::Transient, PreferencesText::tr("Transient")}})
        snap->addItem(label, static_cast<int>(mode));
    selectData(*snap, static_cast<int>(preferences.waveformSnap));
    auto *exportHeaders = new QCheckBox(PreferencesText::tr("Include column headers when exporting metadata"), browsingBox);
    borderless->setChecked(preferences.borderlessWindow);
    keepInTray->setChecked(preferences.keepInTray);
    escapeHides->setChecked(preferences.escapeHides);
    foldersSidebar->setChecked(preferences.foldersSidebarVisible);
    separateChannels->setChecked(preferences.separateWaveformChannels);
    throttle->setChecked(preferences.throttleScans);
    doubleClick->setChecked(preferences.doubleClickAuditions);
    keepPosition->setChecked(preferences.keepPlaybackPosition);
    exportHeaders->setChecked(preferences.metadataExportHeaders);
    browsingForm->addRow(PreferencesText::tr("Folder scan mode"), scanMode);
    browsingForm->addRow(throttle);
    browsingForm->addRow(doubleClick);
    browsingForm->addRow(keepPosition);
    browsingForm->addRow(PreferencesText::tr("After a track ends"), afterTrack);
    browsingForm->addRow(PreferencesText::tr("Snap selection to"), snap);
    browsingForm->addRow(exportHeaders);
    workspaceLayout->addWidget(browsingBox);
    workspaceLayout->addStretch(1);
    const int workspaceTab = tabs->addTab(workspacePage, PreferencesText::tr("Workspace"));

    auto *pathsPage = new QWidget(tabs);
    auto *pathsLayout = new QVBoxLayout(pathsPage);
    auto *pathInfo = new QLabel(PreferencesText::tr("Aliases map saved folders when a profile opens on another operating system."), pathsPage);
    pathInfo->setWordWrap(true);
    pathsLayout->addWidget(pathInfo);
    auto *pathTable = new QTableWidget(0, 3, pathsPage);
    pathTable->setAccessibleName(PreferencesText::tr("Path aliases"));
    pathTable->setHorizontalHeaderLabels({PreferencesText::tr("Alias"), PreferencesText::tr("Windows root"), PreferencesText::tr("Ubuntu root")});
    pathTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    pathTable->verticalHeader()->hide();
    pathTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    pathsLayout->addWidget(pathTable);
    const auto appendAlias = [pathTable](const PathAlias &alias) {
        const auto row = pathTable->rowCount();
        pathTable->insertRow(row);
        pathTable->setItem(row, 0, new QTableWidgetItem(alias.name));
        pathTable->setItem(row, 1, new QTableWidgetItem(alias.windowsRoot));
        pathTable->setItem(row, 2, new QTableWidgetItem(alias.ubuntuRoot));
    };
    for (const auto &alias : std::as_const(preferences.pathAliases))
        appendAlias(alias);
    auto *pathButtons = new QHBoxLayout;
    auto *addAlias = new QPushButton(PreferencesText::tr("Add Alias"), pathsPage);
    auto *removeAlias = new QPushButton(PreferencesText::tr("Remove Alias"), pathsPage);
    pathButtons->addWidget(addAlias);
    pathButtons->addWidget(removeAlias);
    pathButtons->addStretch();
    pathsLayout->addLayout(pathButtons);
    QObject::connect(addAlias, &QPushButton::clicked, pathTable, [pathTable, appendAlias] {
        if (pathTable->rowCount() >= 128)
            return;
        appendAlias({});
        const auto row = pathTable->rowCount() - 1;
        pathTable->setCurrentCell(row, 0);
        pathTable->editItem(pathTable->item(row, 0));
    });
    QObject::connect(removeAlias, &QPushButton::clicked, pathTable, [pathTable] {
        if (pathTable->currentRow() >= 0)
            pathTable->removeRow(pathTable->currentRow());
    });
    auto *pathError = new QLabel(pathsPage);
    pathError->setTextFormat(Qt::PlainText);
    pathError->setWordWrap(true);
    pathError->hide();
    pathsLayout->addWidget(pathError);
    const int pathTab = tabs->addTab(pathsPage, PreferencesText::tr("Path Aliases"));

    // A dialog-level banner rather than a label on one page: a conflict blocks
    // saving from any tab, so its reason and the way back to the field travel
    // with the dialog instead of only appearing next to the field that caused
    // it. The Shortcuts tab carries a count as well, so the cause is visible
    // before the reader switches pages.
    auto *conflictBanner = new QFrame(&dialog);
    conflictBanner->setProperty("role", QStringLiteral("errorBanner"));
    auto *bannerLayout = new QHBoxLayout(conflictBanner);
    bannerLayout->setContentsMargins(10, 6, 6, 6);
    bannerLayout->setSpacing(8);
    auto *bannerText = new QLabel(conflictBanner);
    bannerText->setTextFormat(Qt::PlainText);
    bannerText->setWordWrap(true);
    bannerText->setTextInteractionFlags(Qt::TextSelectableByMouse);
    bannerText->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    auto *review = new QPushButton(PreferencesText::tr("Review"), conflictBanner);
    review->setToolTip(PreferencesText::tr("Show the conflicting fields on the Shortcuts page."));
    bannerLayout->addWidget(bannerText, 1);
    bannerLayout->addWidget(review, 0, Qt::AlignTop);
    conflictBanner->hide();
    layout->addWidget(conflictBanner);

    auto *footer = new QHBoxLayout;
    auto *restoreAll = new QPushButton(PreferencesText::tr("Restore All Defaults"), &dialog);
    restoreAll->setToolTip(PreferencesText::tr("Reset the typography, encoding, playback, workspace and shortcut settings. "
                              "The theme, path aliases, export presets, indexed folders and favorites are kept."));
    auto *appliedNote = new QLabel(&dialog);
    appliedNote->setProperty("role", QStringLiteral("muted"));
    appliedNote->hide();
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    auto *applyButton = buttons->addButton(PreferencesText::tr("Apply"), QDialogButtonBox::ApplyRole);
    footer->addWidget(restoreAll);
    footer->addSpacing(8);
    footer->addWidget(appliedNote, 1);
    footer->addWidget(buttons);
    layout->addLayout(footer);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    const auto previewSettings = [&] {
        TypographyPreferences settings;
        settings.family = family->currentData().toString();
        settings.numericFamily = numeric->currentData().toString();
        settings.weight = weight->currentData().toInt();
        settings.pointSize = size->value() == size->minimum() ? 0 : qMax(6.0, std::round(size->value() * 2) / 2);
        settings.density = static_cast<Density>(density->currentData().toInt());
        settings.cjkLanguage = static_cast<CjkLanguage>(language->currentData().toInt());
        for (int row = 0; row < fallback->count(); ++row)
            settings.fallbackFamilies.append(fallback->item(row)->text());
        return settings;
    };
    const auto updatePreview = [&] { preview->setSettings(previewSettings()); };
    QObject::connect(family, &QComboBox::currentIndexChanged, &dialog, updatePreview);
    QObject::connect(numeric, &QComboBox::currentIndexChanged, &dialog, updatePreview);
    QObject::connect(weight, &QComboBox::currentIndexChanged, &dialog, updatePreview);
    QObject::connect(density, &QComboBox::currentIndexChanged, &dialog, updatePreview);
    QObject::connect(language, &QComboBox::currentIndexChanged, &dialog, updatePreview);
    QObject::connect(size, &QDoubleSpinBox::valueChanged, &dialog, updatePreview);
    QObject::connect(fallback->model(), &QAbstractItemModel::rowsInserted, &dialog, updatePreview);
    QObject::connect(fallback->model(), &QAbstractItemModel::rowsRemoved, &dialog, updatePreview);
    QObject::connect(fallback->model(), &QAbstractItemModel::rowsMoved, &dialog, updatePreview);
    updatePreview();

    // Apply only acknowledges the write; the label fades back out so the footer
    // keeps its height and does not shove the buttons around on each press.
    QTimer appliedTimer(&dialog);
    appliedTimer.setSingleShot(true);
    appliedTimer.setInterval(1800);
    QObject::connect(&appliedTimer, &QTimer::timeout, appliedNote, &QLabel::hide);

    const auto collectPreferences = [&]() -> std::optional<Preferences> {
        pathError->hide();
        QList<PathAlias> aliases;
        QSet<QString> names;
        QSet<QString> windowsRoots;
        QSet<QString> ubuntuRoots;
        for (int row = 0; row < pathTable->rowCount(); ++row) {
            PathAlias alias{pathTable->item(row, 0)->text().trimmed(), pathTable->item(row, 1)->text().trimmed(),
                            pathTable->item(row, 2)->text().trimmed()};
            alias.windowsRoot.replace(u'\\', u'/');
            while (alias.windowsRoot.size() > 3 && alias.windowsRoot.endsWith(u'/'))
                alias.windowsRoot.chop(1);
            while (alias.ubuntuRoot.size() > 1 && alias.ubuntuRoot.endsWith(u'/'))
                alias.ubuntuRoot.chop(1);
            const auto nameKey = alias.name.toCaseFolded();
            const auto windowsKey = alias.windowsRoot.toCaseFolded();
            if (!validPathAlias(alias) || names.contains(nameKey) || windowsRoots.contains(windowsKey)
                || ubuntuRoots.contains(alias.ubuntuRoot)) {
                pathError->setText(PreferencesText::tr("Row %1 needs a unique name and unique absolute roots, such as D:/Sounds and /media/Sounds.")
                    .arg(row + 1));
                pathError->show();
                tabs->setCurrentIndex(pathTab);
                pathTable->setCurrentCell(row, 0);
                return std::nullopt;
            }
            names.insert(nameKey);
            windowsRoots.insert(windowsKey);
            ubuntuRoots.insert(alias.ubuntuRoot);
            aliases.append(std::move(alias));
        }

        Preferences next = preferences;
        next.pathAliases = std::move(aliases);
#if defined(Q_OS_LINUX) || defined(Q_OS_WIN)
        const auto chosenBackend = static_cast<AudioBackend>(backend->currentData().toInt());
        next.audioOutput.backend = chosenBackend;
        // Only a list the reader has seen says anything about the device; an
        // unvisited row must not erase the saved choice.
        if (listedBackends.contains(int(chosenBackend))) {
            const auto typed = outputDevice->currentData().isValid() ? outputDevice->currentData().toString()
                                                                     : outputDevice->currentText().trimmed();
            next.audioOutput.setDevice(chosenBackend, typed);
        }
#endif
        if (recall->isEnabled())
            next.recallShortcut = recall->keySequence().toString(QKeySequence::PortableText);
        next.typography = previewSettings();
        next.language = interfaceLanguage->currentData().toString();
        next.tagEncoding = static_cast<TagEncoding>(globalEncoding->currentData().toInt());
        const int folderChoice = folderEncoding->currentData().toInt();
        if (folderChoice < 0)
            next.folderEncodings.remove(directory);
        else
            next.folderEncodings.insert(directory, static_cast<TagEncoding>(folderChoice));
        next.borderlessWindow = borderless->isChecked();
        next.keepInTray = keepInTray->isChecked();
        next.escapeHides = escapeHides->isChecked();
        next.motion = static_cast<MotionSetting>(motion->currentData().toInt());
        next.foldersSidebarVisible = foldersSidebar->isChecked();
        next.separateWaveformChannels = separateChannels->isChecked();
        next.folderScanMode = static_cast<FolderScanMode>(scanMode->currentData().toInt());
        next.throttleScans = throttle->isChecked();
        next.doubleClickAuditions = doubleClick->isChecked();
        next.keepPlaybackPosition = keepPosition->isChecked();
        next.playbackMode = static_cast<PlaybackMode>(afterTrack->currentData().toInt());
        next.waveformSnap = static_cast<WaveformSnap>(snap->currentData().toInt());
        next.metadataExportHeaders = exportHeaders->isChecked();
        return next;
    };

    QList<ShortcutProblem> problems;
    QSet<QString> blockedBindings;
    const auto warningIcon = dialog.style()->standardIcon(QStyle::SP_MessageBoxWarning);
    const auto validateShortcuts = [&] {
        problems = shortcutProblems(bindings, preferences.shortcuts, recall->keySequence(), recall->isEnabled());
        const auto recallKey = recall->keySequence();
        if (recall->isEnabled() && !recallKey.isEmpty() && !GlobalShortcut::valid(recallKey)) {
            problems.append({ShortcutProblemKind::RecallDuplicate, recallKey, {},
                             PreferencesText::tr("For global recall, use Ctrl, Alt, or the system key with a letter, number, Space, or F1–F11.")});
        }
        QStringList messages;
        blockedBindings.clear();
        for (const auto &problem : std::as_const(problems)) {
            messages.append(QStringLiteral("• ") + problem.message);
            for (const auto &id : problem.bindingIds)
                blockedBindings.insert(id);
        }
        bannerText->setText(messages.join(u'\n'));
        bannerText->setToolTip(bannerText->text());
        conflictBanner->setVisible(!problems.isEmpty());
        const bool valid = problems.isEmpty();
        buttons->button(QDialogButtonBox::Save)->setEnabled(valid);
        applyButton->setEnabled(valid && bool(apply));
        tabs->setTabText(shortcutsTab, valid ? PreferencesText::tr("Shortcuts") : PreferencesText::tr("Shortcuts (%1)").arg(problems.size()));
        for (int row = 0; row < int(order.size()); ++row) {
            const auto &binding = bindings.at(order.at(row));
            auto *name = shortcutTable->item(row, 0);
            if (!name)
                continue;
            const bool bad = blockedBindings.contains(binding.id);
            name->setIcon(bad ? warningIcon : QIcon{});
            name->setToolTip(bad ? PreferencesText::tr("This command shares its key; change it or clear the field.") : QString{});
        }
    };
    QObject::connect(review, &QPushButton::clicked, &dialog, [&] {
        tabs->setCurrentIndex(shortcutsTab);
        shortcutFilter->clear();
        // Landing on the page is not enough when the field sits below the fold;
        // bring the first conflicted command into view and put the cursor in
        // its editor so the chord can be retyped straight away.
        for (int row = 0; row < int(order.size()); ++row) {
            if (!blockedBindings.contains(bindings.at(order.at(row)).id))
                continue;
            shortcutTable->scrollToItem(shortcutTable->item(row, 0));
            shortcutTable->setCurrentCell(row, 1);
            editors.at(order.at(row))->setFocus();
            break;
        }
    });

    // Binding index of the row the user is working on, or -1 when the filter
    // hid everything. The field that has focus wins; otherwise the current row.
    int focusedRow = -1;
    const auto selectedBinding = [&]() -> qsizetype {
        const int row = focusedRow >= 0 ? focusedRow : shortcutTable->currentRow();
        return row >= 0 && row < int(order.size()) ? order.at(row) : qsizetype(-1);
    };
    const auto updateRestore = [&] {
        const auto index = selectedBinding();
        restore->setEnabled(index >= 0 && preferences.shortcuts.contains(bindings.at(index).id));
    };
    for (qsizetype index = 0; index < bindings.size(); ++index) {
        QObject::connect(editors.at(index), &QKeySequenceEdit::keySequenceChanged, &dialog,
                         [&, index](const QKeySequence &key) {
            preferences.shortcuts.insert(bindings.at(index).id,
                                         key.toString(QKeySequence::PortableText));
            updateRestore();
            validateShortcuts();
        });
    }
    // Clicking a field only gives it focus; remember that row so Restore
    // Default acts on the field being edited. Moving the table's current cell
    // from here re-enters the view's focus/edit handling and the accessibility
    // events it raises, which recursed until the stack ran out when several
    // fields were clicked one after another.
    const auto focusRelay = QObject::connect(qApp, &QApplication::focusChanged, &dialog,
                                             [&](QWidget *now, QWidget *) {
        const auto row = editorRow.constFind(now);
        if (row == editorRow.cend())
            return;
        focusedRow = *row;
        updateRestore();
    });
    QObject::connect(shortcutTable, &QTableWidget::currentCellChanged, &dialog,
                     [&](int, int, int, int) {
        focusedRow = -1;
        updateRestore();
    });
    QObject::connect(shortcutFilter, &QLineEdit::textChanged, shortcutTable, [&](const QString &text) {
        const auto needle = text.trimmed();
        for (int row = 0; row < int(order.size()); ++row) {
            const auto &binding = bindings.at(order.at(row));
            QStringList fields{binding.label, defaultText(binding)};
            for (const auto &key : shortcutKeys(binding, preferences.shortcuts))
                fields.append(key.toString(QKeySequence::NativeText));
            const bool match = needle.isEmpty()
                || std::any_of(fields.cbegin(), fields.cend(), [&needle](const QString &field) {
                       return field.contains(needle, Qt::CaseInsensitive);
                   });
            shortcutTable->setRowHidden(row, !match);
        }
        if (shortcutTable->currentRow() >= 0 && shortcutTable->isRowHidden(shortcutTable->currentRow())) {
            shortcutTable->clearSelection();
            shortcutTable->setCurrentItem(nullptr);
            updateRestore();
        }
    });
    QObject::connect(recall, &QKeySequenceEdit::keySequenceChanged, &dialog, validateShortcuts);
    QObject::connect(restore, &QPushButton::clicked, &dialog, [&] {
        const auto index = selectedBinding();
        if (index < 0)
            return;
        const auto &binding = bindings.at(index);
        preferences.shortcuts.remove(binding.id);
        const QSignalBlocker block(editors.at(index));
        editors.at(index)->setKeySequence(binding.defaults.value(0));
        updateRestore();
        validateShortcuts();
    });
    QObject::connect(applyButton, &QPushButton::clicked, &dialog, [&] {
        if (!problems.isEmpty()) {
            tabs->setCurrentIndex(shortcutsTab);
            return;
        }
        const auto next = collectPreferences();
        if (!next)
            return;
        if (apply && !apply(*next)) {
            bannerText->setText(PreferencesText::tr("These settings could not be saved."));
            conflictBanner->show();
            return;
        }
        appliedNote->setText(PreferencesText::tr("Applied."));
        appliedNote->show();
        appliedTimer.start();
    });

    QObject::connect(restoreAll, &QPushButton::clicked, &dialog, [&] {
        QMessageBox box(&dialog);
        box.setIcon(QMessageBox::Question);
        box.setWindowTitle(PreferencesText::tr("Restore All Defaults"));
        box.setText(PreferencesText::tr("Reset the typography, encoding, playback, workspace and shortcut settings? "
                       "Path aliases, export presets, indexed folders, favorites and the theme are kept."));
        auto *restoreButton = box.addButton(PreferencesText::tr("Restore Defaults"), QMessageBox::DestructiveRole);
        box.addButton(QMessageBox::Cancel);
        box.exec();
        if (box.clickedButton() != restoreButton)
            return;
        const Preferences defaults;
        const std::array<QWidget *, 5> typographyControls{family, numeric, weight, density, language};
        for (auto *control : typographyControls) {
            const QSignalBlocker block(control);
            static_cast<QComboBox *>(control)->setCurrentIndex(0);
        }
        {
            const QSignalBlocker block(size);
            size->setValue(size->minimum());
        }
        {
            const QSignalBlocker block(fallback);
            fallback->clear();
        }
        selectData(*density, static_cast<int>(defaults.typography.density));
        selectData(*language, static_cast<int>(defaults.typography.cjkLanguage));
        selectData(*interfaceLanguage, defaults.language);
        selectData(*globalEncoding, static_cast<int>(defaults.tagEncoding));
        folderEncoding->setCurrentIndex(0);
        globalEncoding->setCurrentIndex(globalEncoding->findData(static_cast<int>(defaults.tagEncoding)));
#if defined(Q_OS_LINUX) || defined(Q_OS_WIN)
        preferences.audioOutput = defaults.audioOutput;
        selectData(*backend, static_cast<int>(defaults.audioOutput.backend));
        showOutputDevice();
#endif
        preferences.midiSoundFont.clear();
        showSoundFont();
        recall->clear();
        preferences.shortcuts.clear();
        for (qsizetype index = 0; index < bindings.size(); ++index) {
            const QSignalBlocker block(editors.at(index));
            editors.at(index)->setKeySequence(bindings.at(index).defaults.value(0));
        }
        borderless->setChecked(defaults.borderlessWindow);
        keepInTray->setChecked(defaults.keepInTray);
        escapeHides->setChecked(defaults.escapeHides);
        selectData(*motion, static_cast<int>(defaults.motion));
        foldersSidebar->setChecked(defaults.foldersSidebarVisible);
        separateChannels->setChecked(defaults.separateWaveformChannels);
        throttle->setChecked(defaults.throttleScans);
        doubleClick->setChecked(defaults.doubleClickAuditions);
        keepPosition->setChecked(defaults.keepPlaybackPosition);
        exportHeaders->setChecked(defaults.metadataExportHeaders);
        selectData(*scanMode, static_cast<int>(defaults.folderScanMode));
        selectData(*afterTrack, static_cast<int>(defaults.playbackMode));
        selectData(*snap, static_cast<int>(defaults.waveformSnap));
        updatePreview();
        updateRestore();
        validateShortcuts();
    });

    std::optional<Preferences> collected;
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        if (!problems.isEmpty()) {
            tabs->setCurrentIndex(shortcutsTab);
            return;
        }
        auto next = collectPreferences();
        if (!next)
            return;
        collected = std::move(next);
        dialog.accept();
    });
    updateRestore();
    validateShortcuts();
    tabs->setCurrentIndex(page == PreferencesPage::Metadata ? metadataTab
        : page == PreferencesPage::Playback ? playbackTab
        : page == PreferencesPage::Shortcuts ? shortcutsTab
        : page == PreferencesPage::Workspace ? workspaceTab
        : page == PreferencesPage::PathAliases ? pathTab
        : fontsTab);

    const bool accepted = dialog.exec() == QDialog::Accepted;
    // The relay captures locals declared after the dialog, so they are gone
    // before the dialog is destroyed. A focus change emitted by the teardown
    // (the focused editor clearing focus) would then read freed memory, which
    // crashed the process when the dialog closed with an editor still focused.
    QObject::disconnect(focusRelay);
    if (!accepted || !collected)
        return {};
    return collected;
    return preferences;
}

std::optional<ClipPreset> editClipPreset(QWidget *parent, ClipPreset preset)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(PreferencesText::tr("WAV Export Preset"));
    auto *form = new QFormLayout(&dialog);
    auto *encoding = new QComboBox(&dialog);
    encoding->addItem(PreferencesText::tr("16-bit PCM"), static_cast<int>(ClipEncoding::Pcm16));
    encoding->addItem(PreferencesText::tr("24-bit PCM"), static_cast<int>(ClipEncoding::Pcm24));
    encoding->addItem(PreferencesText::tr("32-bit float"), static_cast<int>(ClipEncoding::Float32));
    selectData(*encoding, static_cast<int>(preset.encoding));
    form->addRow(PreferencesText::tr("&Encoding"), encoding);

    auto *rate = new QComboBox(&dialog);
    rate->addItem(PreferencesText::tr("Same as source"), 0);
    for (const int hz : {8000, 16000, 22050, 24000, 32000, 44100, 48000, 88200, 96000, 176400, 192000, 352800, 384000})
        rate->addItem(PreferencesText::tr("%1 Hz").arg(QLocale().toString(hz)), hz);
    if (preset.sampleRate > 0 && rate->findData(preset.sampleRate) < 0)
        rate->addItem(PreferencesText::tr("%1 Hz").arg(QLocale().toString(preset.sampleRate)), preset.sampleRate);
    selectData(*rate, preset.sampleRate);
    form->addRow(PreferencesText::tr("Sample &rate"), rate);

    auto *channels = new QComboBox(&dialog);
    channels->addItem(PreferencesText::tr("Same as source"), static_cast<int>(ClipChannels::Source));
    channels->addItem(PreferencesText::tr("Mono"), static_cast<int>(ClipChannels::Mono));
    channels->addItem(PreferencesText::tr("Stereo"), static_cast<int>(ClipChannels::Stereo));
    selectData(*channels, static_cast<int>(preset.channels));
    form->addRow(PreferencesText::tr("&Channels"), channels);
    auto *metadata = new QCheckBox(PreferencesText::tr("Retain supported &tags and cues"), &dialog);
    metadata->setChecked(preset.retainMetadata);
    form->addRow(metadata);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form->addRow(buttons);
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;
    return ClipPreset{static_cast<ClipEncoding>(encoding->currentData().toInt()), rate->currentData().toInt(),
                      static_cast<ClipChannels>(channels->currentData().toInt()), metadata->isChecked()};
}

} // namespace somium
