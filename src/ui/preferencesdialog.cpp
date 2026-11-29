#include "ui/preferencesdialog.h"

#include "metadata/export.h"
#include "platform/globalshortcut.h"

#ifdef SOMIUM_HAS_ASIO
#include "audio/asiodrivers.h"
#endif

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFormLayout>
#include <QGuiApplication>
#include <QHeaderView>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSet>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QTabWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace somium {
namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("Preferences", text);
}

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
    box.addItem(tr("Automatic"), static_cast<int>(TagEncoding::Automatic));
    box.addItem(tr("GBK"), static_cast<int>(TagEncoding::Gbk));
    box.addItem(tr("Shift-JIS"), static_cast<int>(TagEncoding::ShiftJis));
    box.addItem(tr("Latin-1"), static_cast<int>(TagEncoding::Latin1));
}

bool reservedShortcut(QKeySequence key)
{
    return key == QKeySequence(Qt::Key_Tab) || key == QKeySequence(Qt::Key_Backtab)
        || key == QKeySequence(Qt::Key_Up) || key == QKeySequence(Qt::Key_Down)
        || QKeySequence::keyBindings(QKeySequence::SelectAll).contains(key);
}

constexpr auto batchFormats = {MetadataFormat::Tsv, MetadataFormat::Csv, MetadataFormat::Json, MetadataFormat::Markdown};

std::optional<MetadataExportPreset> editMetadataPreset(QWidget *parent, MetadataExportPreset preset,
                                                        const QList<MetadataExportPreset> &existing, int editing)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(tr("Metadata Export Preset"));
    auto *form = new QFormLayout(&dialog);
    auto *name = new QLineEdit(preset.name, &dialog);
    name->setMaxLength(100);
    auto *format = new QComboBox(&dialog);
    for (const auto choice : batchFormats)
        format->addItem(metadataFormatName(choice), static_cast<int>(choice));
    format->addItem(metadataFormatName(MetadataFormat::Template), static_cast<int>(MetadataFormat::Template));
    selectData(*format, static_cast<int>(preset.format));
    auto *fields = new QLineEdit(preset.fields.join(QStringLiteral(", ")), &dialog);
    fields->setPlaceholderText(tr("Use visible columns"));
    fields->setToolTip(tr("Enter comma-separated metadata keys in output order, such as file_name, hz, description, full_path."));
    auto *pattern = new QPlainTextEdit(preset.pattern, &dialog);
    pattern->setPlaceholderText(tr("{file_name} | {hz} Hz | {duration} s | {description} | {full_path}"));
    auto *error = new QLabel(&dialog);
    error->setTextFormat(Qt::PlainText);
    error->setWordWrap(true);
    form->addRow(tr("&Name"), name);
    form->addRow(tr("&Format"), format);
    form->addRow(tr("&Field keys"), fields);
    form->addRow(tr("&Template"), pattern);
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
            error->setText(tr("Enter a preset name."));
            return;
        }
        for (int index = 0; index < existing.size(); ++index) {
            if (index != editing && preset.name.compare(existing[index].name, Qt::CaseInsensitive) == 0) {
                error->setText(tr("Choose a unique preset name."));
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
                error->setText(tr("Enter up to 64 field keys of at most 100 characters each."));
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
    dialog.setWindowTitle(tr("Metadata Export Presets"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *list = new QListWidget(&dialog);
    list->setAccessibleName(tr("Saved metadata presets"));
    layout->addWidget(list);
    auto *actions = new QHBoxLayout;
    auto *add = new QPushButton(tr("Add…"), &dialog);
    auto *edit = new QPushButton(tr("Edit…"), &dialog);
    auto *remove = new QPushButton(tr("Remove"), &dialog);
    for (auto *button : {add, edit, remove})
        actions->addWidget(button);
    actions->addStretch();
    layout->addLayout(actions);
    auto *options = new QFormLayout;
    auto *quickCopy = new QComboBox(&dialog);
    options->addRow(tr("&Quick copy"), quickCopy);
    layout->addLayout(options);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);

    const auto refresh = [&](int selected, const QVariant &choice) {
        list->clear();
        quickCopy->clear();
        for (const auto format : batchFormats)
            quickCopy->addItem(tr("Visible Columns (%1)").arg(metadataFormatName(format)), static_cast<int>(format));
        for (const auto &preset : presets) {
            list->addItem(tr("%1 (%2)").arg(preset.name, metadataFormatName(preset.format)));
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

QList<QKeySequence> shortcutKeys(const ShortcutBinding &binding, const QHash<QString, QString> &overrides)
{
    const auto entry = overrides.constFind(binding.id);
    if (entry == overrides.cend())
        return binding.defaults;
    if (entry->isEmpty())
        return {};
    const auto key = QKeySequence::fromString(*entry, QKeySequence::PortableText);
    if (key.count() != 1 || key[0].key() == Qt::Key_unknown || reservedShortcut(key))
        return binding.defaults;
    return {key};
}

std::optional<Preferences> editPreferences(QWidget *parent, Preferences preferences, const QString &directory,
                                            const QList<ShortcutBinding> &bindings)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(tr("Somium Preferences"));
    dialog.setFont(parent->font());
    auto *layout = new QVBoxLayout(&dialog);
    auto *tabs = new QTabWidget(&dialog);
    layout->addWidget(tabs);

    auto *fontsPage = new QWidget(tabs);
    auto *fontSettings = new QFormLayout(fontsPage);
    auto installed = QFontDatabase::families();
    installed.removeIf([](const QString &family) { return QFontDatabase::isPrivateFamily(family); });

    const auto &saved = preferences.typography;
    auto *family = fontControl(fontsPage, installed, saved.family, tr("System UI font"));
    auto *numeric = fontControl(fontsPage, installed, saved.numericFamily, tr("Automatic tabular font"));
    auto *weight = new QComboBox(fontsPage);
    weight->addItem(tr("System"), 0);
    weight->addItem(tr("Thin"), QFont::Thin);
    weight->addItem(tr("Extra Light"), QFont::ExtraLight);
    weight->addItem(tr("Light"), QFont::Light);
    weight->addItem(tr("Normal"), QFont::Normal);
    weight->addItem(tr("Medium"), QFont::Medium);
    weight->addItem(tr("Demi Bold"), QFont::DemiBold);
    weight->addItem(tr("Bold"), QFont::Bold);
    weight->addItem(tr("Extra Bold"), QFont::ExtraBold);
    weight->addItem(tr("Black"), QFont::Black);
    selectData(*weight, saved.weight);

    auto *size = new QDoubleSpinBox(fontsPage);
    size->setRange(5.5, 64);
    size->setDecimals(1);
    size->setSingleStep(0.5);
    size->setSuffix(tr(" pt"));
    size->setSpecialValueText(tr("System"));
    size->setValue(saved.pointSize > 0 ? saved.pointSize : size->minimum());

    auto *density = new QComboBox(fontsPage);
    density->addItem(tr("Compact"), static_cast<int>(Density::Compact));
    density->addItem(tr("Standard"), static_cast<int>(Density::Standard));
    density->addItem(tr("Comfortable"), static_cast<int>(Density::Comfortable));
    selectData(*density, static_cast<int>(saved.density));

    auto *language = new QComboBox(fontsPage);
    language->addItem(tr("System language"), static_cast<int>(CjkLanguage::System));
    language->addItem(tr("Simplified Chinese"), static_cast<int>(CjkLanguage::SimplifiedChinese));
    language->addItem(tr("Traditional Chinese"), static_cast<int>(CjkLanguage::TraditionalChinese));
    language->addItem(tr("Japanese"), static_cast<int>(CjkLanguage::Japanese));
    language->addItem(tr("Korean"), static_cast<int>(CjkLanguage::Korean));
    selectData(*language, static_cast<int>(saved.cjkLanguage));

    auto *fallback = new QListWidget(fontsPage);
    fallback->setDragDropMode(QAbstractItemView::InternalMove);
    fallback->setAccessibleName(tr("Font fallback order"));
    fallback->addItems(saved.fallbackFamilies);
    auto *addFamily = fontControl(fontsPage, installed, {}, {});
    addFamily->setAccessibleName(tr("Fallback font to add"));
    auto *add = new QPushButton(tr("Add"), fontsPage);
    auto *remove = new QPushButton(tr("Remove"), fontsPage);
    auto *up = new QPushButton(tr("Move Up"), fontsPage);
    auto *down = new QPushButton(tr("Move Down"), fontsPage);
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

    fontSettings->addRow(tr("UI font"), family);
    fontSettings->addRow(tr("Weight"), weight);
    fontSettings->addRow(tr("Size"), size);
    fontSettings->addRow(tr("Row density"), density);
    fontSettings->addRow(tr("Numeric font"), numeric);
    fontSettings->addRow(tr("CJK glyphs"), language);
    fontSettings->addRow(tr("Font fallback order"), fallback);
    fontSettings->addRow(verbs);
    tabs->addTab(fontsPage, tr("Typography"));

    auto *metadataPage = new QWidget(tabs);
    auto *metadataSettings = new QFormLayout(metadataPage);
    auto *globalEncoding = new QComboBox(metadataPage);
    addEncodingChoices(*globalEncoding);
    selectData(*globalEncoding, static_cast<int>(preferences.tagEncoding));
    auto *folderEncoding = new QComboBox(metadataPage);
    folderEncoding->addItem(tr("Use global setting"), -1);
    addEncodingChoices(*folderEncoding);
    if (preferences.folderEncodings.contains(directory))
        selectData(*folderEncoding, static_cast<int>(preferences.folderEncodings.value(directory)));
    auto *path = new QLabel(directory, metadataPage);
    path->setTextFormat(Qt::PlainText);
    path->setWordWrap(true);
    path->setTextInteractionFlags(Qt::TextSelectableByMouse);
    metadataSettings->addRow(tr("Global fallback"), globalEncoding);
    metadataSettings->addRow(tr("Current folder"), path);
    metadataSettings->addRow(tr("Folder fallback"), folderEncoding);
    auto *metadataPresets = new QPushButton(tr("Metadata Export Presets…"), metadataPage);
    metadataSettings->addRow(metadataPresets);
    QObject::connect(metadataPresets, &QPushButton::clicked, metadataPage, [&] { editMetadataPresets(&dialog, preferences); });
    tabs->addTab(metadataPage, tr("Metadata"));

    auto *playbackPage = new QWidget(tabs);
    auto *playbackSettings = new QFormLayout(playbackPage);
#if defined(Q_OS_LINUX) || defined(Q_OS_WIN)
    auto *backend = new QComboBox(playbackPage);
    backend->addItem(tr("Automatic"), static_cast<int>(AudioBackend::Automatic));
#ifdef Q_OS_WIN
    backend->addItem(tr("WASAPI shared"), static_cast<int>(AudioBackend::WasapiShared));
    backend->addItem(tr("WASAPI exclusive"), static_cast<int>(AudioBackend::WasapiExclusive));
    backend->addItem(QStringLiteral("DirectSound"), static_cast<int>(AudioBackend::DirectSound));
#ifdef SOMIUM_HAS_ASIO
    backend->addItem(QStringLiteral("ASIO"), static_cast<int>(AudioBackend::Asio));
#endif
#else
#ifdef SOMIUM_HAS_PIPEWIRE
    backend->addItem(QStringLiteral("PipeWire"), static_cast<int>(AudioBackend::PipeWire));
#endif
    backend->addItem(tr("ALSA (direct)"), static_cast<int>(AudioBackend::Alsa));
#ifdef SOMIUM_HAS_JACK
    backend->addItem(QStringLiteral("JACK"), static_cast<int>(AudioBackend::Jack));
#endif
#endif
    backend->addItem(QStringLiteral("Qt Multimedia"), static_cast<int>(AudioBackend::Qt));
    selectData(*backend, static_cast<int>(preferences.audioOutput.backend));
    playbackSettings->addRow(tr("Audio backend"), backend);
#endif
#ifdef SOMIUM_HAS_ASIO
    auto *asioDriver = new QComboBox(playbackPage);
    asioDriver->addItem(tr("First available driver"), QString{});
    const auto registry = asioDriverRegistry();
    for (const auto &driver : registry.childGroups())
        asioDriver->addItem(asioDriverDescription(registry, driver), driver);
    const auto &savedDriver = preferences.audioOutput.asioDriver;
    if (!savedDriver.isEmpty() && asioDriver->findData(savedDriver) < 0)
        asioDriver->addItem(tr("%1 (unavailable)").arg(savedDriver), savedDriver);
    selectData(*asioDriver, savedDriver);
    playbackSettings->addRow(tr("ASIO driver"), asioDriver);
    const auto showAsioDriver = [playbackSettings, backend, asioDriver] {
        playbackSettings->setRowVisible(asioDriver, backend->currentData().toInt() == static_cast<int>(AudioBackend::Asio));
    };
    QObject::connect(backend, &QComboBox::currentIndexChanged, playbackPage, showAsioDriver);
    showAsioDriver();
#endif
#ifdef Q_OS_LINUX
    auto *pcm = new QLineEdit(preferences.audioOutput.alsaPcm, playbackPage);
    pcm->setPlaceholderText(tr("First ALSA hardware card"));
    pcm->setMaxLength(512);
    playbackSettings->addRow(tr("ALSA PCM"), pcm);
    const auto showPcm = [playbackSettings, backend, pcm] {
        playbackSettings->setRowVisible(pcm, backend->currentData().toInt() == static_cast<int>(AudioBackend::Alsa));
    };
    QObject::connect(backend, &QComboBox::currentIndexChanged, playbackPage, showPcm);
    showPcm();
#endif
    auto *soundFont = new QLabel(playbackPage);
    soundFont->setTextFormat(Qt::PlainText);
    soundFont->setWordWrap(true);
    soundFont->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto *chooseSoundFont = new QPushButton(tr("Choose SoundFont…"), playbackPage);
    auto *resetSoundFont = new QPushButton(tr("Use Default"), playbackPage);
    auto *soundFontButtons = new QHBoxLayout;
    soundFontButtons->addWidget(chooseSoundFont);
    soundFontButtons->addWidget(resetSoundFont);
    const auto showSoundFont = [&] {
        soundFont->setText(preferences.midiSoundFont.isEmpty() ? tr("Automatic") : preferences.midiSoundFont);
        resetSoundFont->setEnabled(!preferences.midiSoundFont.isEmpty());
    };
    showSoundFont();
    QObject::connect(chooseSoundFont, &QPushButton::clicked, playbackPage, [&] {
        const auto selected = QFileDialog::getOpenFileName(&dialog, tr("Choose MIDI SoundFont"),
            preferences.midiSoundFont.isEmpty() ? directory : preferences.midiSoundFont, tr("SoundFont files (*.sf2)"));
        if (!selected.isEmpty()) {
            preferences.midiSoundFont = selected;
            showSoundFont();
        }
    });
    QObject::connect(resetSoundFont, &QPushButton::clicked, playbackPage, [&] {
        preferences.midiSoundFont.clear();
        showSoundFont();
    });
    playbackSettings->addRow(tr("MIDI SoundFont"), soundFont);
    playbackSettings->addRow(soundFontButtons);
    tabs->addTab(playbackPage, tr("Playback"));

    auto *shortcutPage = new QWidget(tabs);
    auto *shortcutSettings = new QFormLayout(shortcutPage);
    auto *commands = new QComboBox(shortcutPage);
    for (const auto &binding : bindings)
        commands->addItem(binding.label);
    auto *sequence = new QKeySequenceEdit(shortcutPage);
    sequence->setMaximumSequenceLength(1);
    sequence->setClearButtonEnabled(true);
    auto *defaults = new QLabel(shortcutPage);
    defaults->setTextFormat(Qt::PlainText);
    auto *restore = new QPushButton(tr("Restore Default"), shortcutPage);
    auto *error = new QLabel(shortcutPage);
    error->setTextFormat(Qt::PlainText);
    error->setWordWrap(true);
    error->hide();
    shortcutSettings->addRow(tr("Command"), commands);
    shortcutSettings->addRow(tr("Shortcut"), sequence);
    shortcutSettings->addRow(tr("Default"), defaults);
    shortcutSettings->addRow(restore);
    auto *recall = new QKeySequenceEdit(shortcutPage);
    recall->setMaximumSequenceLength(1);
    recall->setClearButtonEnabled(true);
    recall->setKeySequence(QKeySequence::fromString(preferences.recallShortcut, QKeySequence::PortableText));
    recall->setEnabled(GlobalShortcut::supported());
    shortcutSettings->addRow(tr("Global recall"), recall);
    if (!recall->isEnabled() || QGuiApplication::platformName().startsWith(u"wayland")) {
        auto *desktop = new QLabel(tr("Configure Somium --toggle in your desktop keyboard settings."), shortcutPage);
        desktop->setWordWrap(true);
        shortcutSettings->addRow(desktop);
    }
    shortcutSettings->addRow(error);
    tabs->addTab(shortcutPage, tr("Shortcuts"));

    auto *pathsPage = new QWidget(tabs);
    auto *pathsLayout = new QVBoxLayout(pathsPage);
    auto *pathInfo = new QLabel(tr("Aliases map saved folders when a profile opens on another operating system."), pathsPage);
    pathInfo->setWordWrap(true);
    pathsLayout->addWidget(pathInfo);
    auto *pathTable = new QTableWidget(0, 3, pathsPage);
    pathTable->setAccessibleName(tr("Path aliases"));
    pathTable->setHorizontalHeaderLabels({tr("Alias"), tr("Windows root"), tr("Ubuntu root")});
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
    auto *addAlias = new QPushButton(tr("Add Alias"), pathsPage);
    auto *removeAlias = new QPushButton(tr("Remove Alias"), pathsPage);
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
    const int pathTab = tabs->addTab(pathsPage, tr("Path Aliases"));

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    const auto validateShortcuts = [&] {
        QHash<QKeySequence, qsizetype> claimed;
        QString problem;
        for (qsizetype index = 0; index < bindings.size() && problem.isEmpty(); ++index) {
            const auto &binding = bindings.at(index);
            const auto customText = preferences.shortcuts.value(binding.id);
            const auto customKey = QKeySequence::fromString(customText, QKeySequence::PortableText);
            if (!customText.isEmpty() && reservedShortcut(customKey)) {
                problem = tr("%1 uses a key reserved for navigation or selection.").arg(binding.label);
                break;
            }
            for (const auto &key : shortcutKeys(binding, preferences.shortcuts)) {
                const auto other = claimed.constFind(key);
                if (other != claimed.cend() && *other != index) {
                    problem = tr("%1 is assigned to both %2 and %3.")
                        .arg(key.toString(QKeySequence::NativeText), bindings.at(*other).label, binding.label);
                    break;
                }
                claimed.insert(key, index);
            }
        }
        const auto recallKey = recall->keySequence();
        if (problem.isEmpty() && recall->isEnabled() && !recallKey.isEmpty()) {
            if (!GlobalShortcut::valid(recallKey)) {
                problem = tr("For global recall, use Ctrl, Alt, or the system key with a letter, number, Space, or F1–F11.");
            } else if (const auto other = claimed.constFind(recallKey); other != claimed.cend()) {
                problem = tr("%1 is assigned to both global recall and %2.")
                    .arg(recallKey.toString(QKeySequence::NativeText), bindings.at(*other).label);
            }
        }
        error->setText(problem);
        error->setVisible(!problem.isEmpty());
        buttons->button(QDialogButtonBox::Save)->setEnabled(problem.isEmpty());
    };
    const auto showShortcut = [&] {
        const int index = commands->currentIndex();
        if (index < 0)
            return;
        const auto &binding = bindings.at(index);
        const QSignalBlocker block(sequence);
        sequence->setKeySequence(shortcutKeys(binding, preferences.shortcuts).value(0));
        QStringList labels;
        for (const auto &key : binding.defaults)
            labels.append(key.toString(QKeySequence::NativeText));
        defaults->setText(labels.isEmpty() ? tr("Unassigned") : labels.join(QStringLiteral(", ")));
        validateShortcuts();
    };
    QObject::connect(commands, &QComboBox::currentIndexChanged, &dialog, showShortcut);
    QObject::connect(sequence, &QKeySequenceEdit::keySequenceChanged, &dialog, [&](const QKeySequence &key) {
        const auto &binding = bindings.at(commands->currentIndex());
        preferences.shortcuts.insert(binding.id, key.toString(QKeySequence::PortableText));
        validateShortcuts();
    });
    QObject::connect(recall, &QKeySequenceEdit::keySequenceChanged, &dialog, validateShortcuts);
    QObject::connect(restore, &QPushButton::clicked, &dialog, [&] {
        preferences.shortcuts.remove(bindings.at(commands->currentIndex()).id);
        showShortcut();
    });
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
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
                pathError->setText(tr("Row %1 needs a unique name and unique absolute roots, such as D:/Sounds and /media/Sounds.")
                    .arg(row + 1));
                pathError->show();
                tabs->setCurrentIndex(pathTab);
                pathTable->setCurrentCell(row, 0);
                return;
            }
            names.insert(nameKey);
            windowsRoots.insert(windowsKey);
            ubuntuRoots.insert(alias.ubuntuRoot);
            aliases.append(std::move(alias));
        }
        preferences.pathAliases = std::move(aliases);
        dialog.accept();
    });
    showShortcut();

    if (dialog.exec() != QDialog::Accepted)
        return {};
#if defined(Q_OS_LINUX) || defined(Q_OS_WIN)
    preferences.audioOutput.backend = static_cast<AudioBackend>(backend->currentData().toInt());
#endif
#ifdef Q_OS_LINUX
    preferences.audioOutput.alsaPcm = pcm->text().trimmed();
#endif
#ifdef SOMIUM_HAS_ASIO
    preferences.audioOutput.asioDriver = asioDriver->currentData().toString();
#endif
    if (recall->isEnabled())
        preferences.recallShortcut = recall->keySequence().toString(QKeySequence::PortableText);

    auto &typography = preferences.typography;
    typography.family = family->currentData().toString();
    typography.numericFamily = numeric->currentData().toString();
    typography.weight = weight->currentData().toInt();
    typography.pointSize = size->value() == size->minimum() ? 0 : qMax(6.0, std::round(size->value() * 2) / 2);
    typography.density = static_cast<Density>(density->currentData().toInt());
    typography.cjkLanguage = static_cast<CjkLanguage>(language->currentData().toInt());
    typography.fallbackFamilies.clear();
    for (int row = 0; row < fallback->count(); ++row)
        typography.fallbackFamilies.append(fallback->item(row)->text());

    preferences.tagEncoding = static_cast<TagEncoding>(globalEncoding->currentData().toInt());
    const int folderChoice = folderEncoding->currentData().toInt();
    if (folderChoice < 0)
        preferences.folderEncodings.remove(directory);
    else
        preferences.folderEncodings.insert(directory, static_cast<TagEncoding>(folderChoice));
    return preferences;
}

std::optional<ClipPreset> editClipPreset(QWidget *parent, ClipPreset preset)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(tr("WAV Export Preset"));
    auto *form = new QFormLayout(&dialog);
    auto *encoding = new QComboBox(&dialog);
    encoding->addItem(tr("16-bit PCM"), static_cast<int>(ClipEncoding::Pcm16));
    encoding->addItem(tr("24-bit PCM"), static_cast<int>(ClipEncoding::Pcm24));
    encoding->addItem(tr("32-bit float"), static_cast<int>(ClipEncoding::Float32));
    selectData(*encoding, static_cast<int>(preset.encoding));
    form->addRow(tr("&Encoding"), encoding);

    auto *rate = new QComboBox(&dialog);
    rate->addItem(tr("Same as source"), 0);
    for (const int hz : {8000, 16000, 22050, 24000, 32000, 44100, 48000, 88200, 96000, 176400, 192000, 352800, 384000})
        rate->addItem(tr("%1 Hz").arg(QLocale().toString(hz)), hz);
    if (preset.sampleRate > 0 && rate->findData(preset.sampleRate) < 0)
        rate->addItem(tr("%1 Hz").arg(QLocale().toString(preset.sampleRate)), preset.sampleRate);
    selectData(*rate, preset.sampleRate);
    form->addRow(tr("Sample &rate"), rate);

    auto *channels = new QComboBox(&dialog);
    channels->addItem(tr("Same as source"), static_cast<int>(ClipChannels::Source));
    channels->addItem(tr("Mono"), static_cast<int>(ClipChannels::Mono));
    channels->addItem(tr("Stereo"), static_cast<int>(ClipChannels::Stereo));
    selectData(*channels, static_cast<int>(preset.channels));
    form->addRow(tr("&Channels"), channels);
    auto *metadata = new QCheckBox(tr("Retain supported &tags and cues"), &dialog);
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
