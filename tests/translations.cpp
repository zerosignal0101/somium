#include <QCoreApplication>
#include <QTranslator>

#include <cstddef>
#include <cstdio>

// Checks that one compiled catalogue actually carries the visible strings of
// its language, and that a message without a translation falls back to the
// English source instead of an empty label. The catalogue to load is named on
// the command line, so every shipped language gets its own ctest entry.

namespace {

struct Expectation {
    const char *context;
    const char *source;
    const char *translation;
};

struct Catalogue {
    const char *language;
    const Expectation *expectations;
    std::size_t count;
};

// The preference pages translate through PreferencesText, so their strings
// live under the Preferences context rather than the source-file context.
constexpr Expectation zhCN[] = {
    {"somium::MainWindow", "&File", "文件(&F)"},
    {"somium::MainWindow", "Follow System Colors", "跟随系统配色"},
    {"Preferences", "Somium Preferences", "Somium 首选项"},
    {"Preferences", "Interface language", "界面语言"},
    {"BatchDock", "Batch Targets", "批处理目标"},
    {"FileMetadata", "Size", "大小"},
    {"FileModel", "Full Path", "完整路径"},
    {"WaveMetadata", "Project", "项目"},
    {"WaveMetadata", "iXML Version", "iXML 版本"},
    {"SearchFields", "Bit depth.", "位深。"},
    {"FormatMark", "Stems", "分轨"},
    {"ScanMode", "Detail", "详细"},
    {"Query", "Enter a search value.", "请输入搜索值。"},
    {"MainWindow", "Has Description", "有描述"},
    {"TagWrite", "Unknown ID3 field.", "未知的 ID3 字段。"},
};

constexpr Expectation zhTW[] = {
    {"somium::MainWindow", "&File", "檔案(&F)"},
    {"somium::MainWindow", "Follow System Colors", "跟隨系統配色"},
    {"Preferences", "Somium Preferences", "Somium 偏好設定"},
    {"Preferences", "Interface language", "介面語言"},
    {"BatchDock", "Batch Targets", "批次處理目標"},
    {"FileMetadata", "Size", "大小"},
    {"FileModel", "Full Path", "完整路徑"},
    {"WaveMetadata", "Project", "專案"},
    {"WaveMetadata", "iXML Version", "iXML 版本"},
    {"SearchFields", "Bit depth.", "位元深度。"},
    {"FormatMark", "Stems", "分軌"},
    {"ScanMode", "Detail", "詳細"},
    {"Query", "Enter a search value.", "請輸入搜尋值。"},
    {"MainWindow", "Has Description", "有描述"},
    {"TagWrite", "Unknown ID3 field.", "未知的 ID3 欄位。"},
};

constexpr Expectation de[] = {
    {"somium::MainWindow", "&File", "&Datei"},
    {"somium::MainWindow", "Follow System Colors", "Systemfarben folgen"},
    {"Preferences", "Somium Preferences", "Somium-Einstellungen"},
    {"Preferences", "Interface language", "Sprache der Oberfläche"},
    {"BatchDock", "Batch Targets", "Batch-Ziele"},
    {"FileMetadata", "Size", "Größe"},
    {"FileModel", "Full Path", "Vollständiger Pfad"},
    {"WaveMetadata", "Project", "Projekt"},
    {"WaveMetadata", "iXML Version", "iXML-Version"},
    {"SearchFields", "Bit depth.", "Bittiefe."},
    {"FormatMark", "Stems", "Stems"},
    {"ScanMode", "Detail", "Detail"},
    {"Query", "Enter a search value.", "Geben Sie einen Suchwert ein."},
    {"MainWindow", "Has Description", "Hat Beschreibung"},
    {"TagWrite", "Unknown ID3 field.", "Unbekanntes ID3-Feld."},
};

constexpr Expectation es[] = {
    {"somium::MainWindow", "&File", "&Archivo"},
    {"somium::MainWindow", "Follow System Colors", "Seguir los colores del sistema"},
    {"Preferences", "Somium Preferences", "Preferencias de Somium"},
    {"Preferences", "Interface language", "Idioma de la interfaz"},
    {"BatchDock", "Batch Targets", "Destinos de lote"},
    {"FileMetadata", "Size", "Tamaño"},
    {"FileModel", "Full Path", "Ruta completa"},
    {"WaveMetadata", "Project", "Proyecto"},
    {"WaveMetadata", "iXML Version", "Versión iXML"},
    {"SearchFields", "Bit depth.", "Profundidad de bits."},
    {"FormatMark", "Stems", "Pistas separadas"},
    {"ScanMode", "Detail", "Detalle"},
    {"Query", "Enter a search value.", "Introduzca un valor de búsqueda."},
    {"MainWindow", "Has Description", "Tiene descripción"},
    {"TagWrite", "Unknown ID3 field.", "Campo ID3 desconocido."},
};

constexpr Expectation fr[] = {
    {"somium::MainWindow", "&File", "&Fichier"},
    {"somium::MainWindow", "Follow System Colors", "Suivre les couleurs du système"},
    {"Preferences", "Somium Preferences", "Préférences de Somium"},
    {"Preferences", "Interface language", "Langue de l’interface"},
    {"BatchDock", "Batch Targets", "Cibles de lot"},
    {"FileMetadata", "Size", "Taille"},
    {"FileModel", "Full Path", "Chemin complet"},
    {"WaveMetadata", "Project", "Projet"},
    {"WaveMetadata", "iXML Version", "Version iXML"},
    {"SearchFields", "Bit depth.", "Profondeur de bits."},
    {"FormatMark", "Stems", "Pistes séparées"},
    {"ScanMode", "Detail", "Détail"},
    {"Query", "Enter a search value.", "Saisissez une valeur de recherche."},
    {"MainWindow", "Has Description", "A une description"},
    {"TagWrite", "Unknown ID3 field.", "Champ ID3 inconnu."},
};

constexpr Expectation ja[] = {
    {"somium::MainWindow", "&File", "ファイル(&F)"},
    {"somium::MainWindow", "Follow System Colors", "システムの配色に従う"},
    {"Preferences", "Somium Preferences", "Somium 環境設定"},
    {"Preferences", "Interface language", "インターフェースの言語"},
    {"BatchDock", "Batch Targets", "バッチターゲット"},
    {"FileMetadata", "Size", "サイズ"},
    {"FileModel", "Full Path", "フルパス"},
    {"WaveMetadata", "Project", "プロジェクト"},
    {"WaveMetadata", "iXML Version", "iXML バージョン"},
    {"SearchFields", "Bit depth.", "ビット深度。"},
    {"FormatMark", "Stems", "ステム"},
    {"ScanMode", "Detail", "詳細"},
    {"Query", "Enter a search value.", "検索値を入力してください。"},
    {"MainWindow", "Has Description", "説明あり"},
    {"TagWrite", "Unknown ID3 field.", "不明な ID3 フィールド。"},
};

constexpr Expectation ru[] = {
    {"somium::MainWindow", "&File", "&Файл"},
    {"somium::MainWindow", "Follow System Colors", "Следовать цветам системы"},
    {"Preferences", "Somium Preferences", "Настройки Somium"},
    {"Preferences", "Interface language", "Язык интерфейса"},
    {"BatchDock", "Batch Targets", "Цели пакетов"},
    {"FileMetadata", "Size", "Размер"},
    {"FileModel", "Full Path", "Полный путь"},
    {"WaveMetadata", "Project", "Проект"},
    {"WaveMetadata", "iXML Version", "Версия iXML"},
    {"SearchFields", "Bit depth.", "Разрядность."},
    {"FormatMark", "Stems", "Стемы"},
    {"ScanMode", "Detail", "Подробно"},
    {"Query", "Enter a search value.", "Введите значение для поиска."},
    {"MainWindow", "Has Description", "Есть описание"},
    {"TagWrite", "Unknown ID3 field.", "Неизвестное поле ID3."},
};

constexpr Catalogue catalogues[] = {
    {"zh_CN", zhCN, std::size(zhCN)},
    {"zh_TW", zhTW, std::size(zhTW)},
    {"de", de, std::size(de)},
    {"es", es, std::size(es)},
    {"fr", fr, std::size(fr)},
    {"ja", ja, std::size(ja)},
    {"ru", ru, std::size(ru)},
};

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication application(argc, argv);
    if (argc < 3) {
        std::fprintf(stderr, "usage: somium_i18n_test <language> <somium_<language>.qm>\n");
        return 2;
    }
    const auto language = QString::fromLocal8Bit(argv[1]);
    const Catalogue *catalogue = nullptr;
    for (const auto &candidate : catalogues) {
        if (language == QString::fromLatin1(candidate.language)) {
            catalogue = &candidate;
            break;
        }
    }
    if (catalogue == nullptr) {
        std::fprintf(stderr, "no expectations for %s\n", argv[1]);
        return 2;
    }
    QTranslator translator;
    if (!translator.load(QString::fromLocal8Bit(argv[2]))) {
        std::fprintf(stderr, "could not load %s\n", argv[2]);
        return 1;
    }
    application.installTranslator(&translator);
    for (std::size_t index = 0; index < catalogue->count; ++index) {
        const auto &expectation = catalogue->expectations[index];
        const auto actual = QCoreApplication::translate(expectation.context, expectation.source);
        if (actual != QString::fromUtf8(expectation.translation)) {
            std::fprintf(stderr, "unexpected translation for %s: %s\n",
                         expectation.source, qUtf8Printable(actual));
            return 1;
        }
    }
    const auto fallback = QCoreApplication::translate("somium::MainWindow", "A message nobody translated");
    if (fallback != QStringLiteral("A message nobody translated")) {
        std::fprintf(stderr, "unexpected fallback: %s\n", qUtf8Printable(fallback));
        return 1;
    }
    return 0;
}
