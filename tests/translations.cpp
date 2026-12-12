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
    const auto file = QCoreApplication::translate("somium::MainWindow", "&File");
    const auto follow = QCoreApplication::translate("somium::MainWindow", "Follow System Colors");
    const auto preferences = QCoreApplication::translate("somium", "Somium Preferences");
    // The preference pages translate through PreferencesText, so their strings
    // live under the Preferences context rather than the source-file context.
    const auto language = QCoreApplication::translate("Preferences", "Interface language");
    const auto fallback = QCoreApplication::translate("somium::MainWindow", "A message nobody translated");
    if (file != QStringLiteral("文件(&F)") || follow != QStringLiteral("跟随系统配色")
        || preferences != QStringLiteral("Somium 首选项")
        || language != QStringLiteral("界面语言")
        || fallback != QStringLiteral("A message nobody translated")) {
        std::fprintf(stderr, "unexpected translations: %s / %s / %s / %s\n",
                     qUtf8Printable(file), qUtf8Printable(follow), qUtf8Printable(preferences),
                     qUtf8Printable(language));
        return 1;
    }
    return 0;
}
