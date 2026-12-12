#include <QCoreApplication>
#include <QTranslator>

#include <cstdio>

// Checks that the zh_CN catalogue embedded with the application actually
// carries the visible strings, and that a message without a translation falls
// back to the English source instead of an empty label.
int main(int argc, char *argv[])
{
    QCoreApplication application(argc, argv);
    if (argc < 2) {
        std::fprintf(stderr, "usage: somium_i18n_test <somium_zh_CN.qm>\n");
        return 2;
    }
    QTranslator translator;
    if (!translator.load(QString::fromLocal8Bit(argv[1]))) {
        std::fprintf(stderr, "could not load %s\n", argv[1]);
        return 1;
    }
    application.installTranslator(&translator);
    // The preference pages translate through PreferencesText, so their strings
    // live under the Preferences context rather than the source-file context.
    struct Expectation {
        const char *context;
        const char *source;
        const char *translation;
    };
    const Expectation expectations[] = {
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
    for (const auto &expectation : expectations) {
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
