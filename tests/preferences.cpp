#include "ui/shortcutconflicts.h"

#include <QGuiApplication>
#include <QTemporaryDir>

#include "storage/profile.h"
#include <QKeySequence>

namespace {

using namespace somium;

ShortcutBinding binding(const QString &id, const QString &label, const QKeySequence &key)
{
    return {id, label, {key}};
}

bool resolvesDefaults()
{
    const QList<ShortcutBinding> bindings{
        binding(QStringLiteral("play"), QStringLiteral("Play or Pause"), QKeySequence(Qt::Key_Space)),
        binding(QStringLiteral("rename"), QStringLiteral("Rename"), QKeySequence(Qt::Key_F2)),
    };
    QHash<QString, QString> overrides;
    if (shortcutKeys(bindings.at(0), overrides) != bindings.at(0).defaults)
        return false;
    overrides.insert(QStringLiteral("play"), QKeySequence(Qt::CTRL | Qt::Key_P).toString(QKeySequence::PortableText));
    if (shortcutKeys(bindings.at(0), overrides) != QList<QKeySequence>{QKeySequence(Qt::CTRL | Qt::Key_P)})
        return false;
    // A cleared field means the command answers to nothing, not to its default.
    overrides.insert(QStringLiteral("play"), QString{});
    if (!shortcutKeys(bindings.at(0), overrides).isEmpty())
        return false;
    // Tab, the arrows and Select-all stay with navigation and text entry, so a
    // stored chord that claims one falls back instead of stealing it, and the
    // dialog is told why the override cannot be saved.
    overrides.insert(QStringLiteral("play"), QKeySequence(Qt::Key_Down).toString(QKeySequence::PortableText));
    const auto problems = shortcutProblems(bindings, overrides, {}, false);
    return shortcutKeys(bindings.at(0), overrides) == bindings.at(0).defaults
        && problems.size() == 1 && problems.constFirst().kind == ShortcutProblemKind::ReservedKey
        && problems.constFirst().bindingIds == QList<QString>{QStringLiteral("play")};
}

bool reportsDuplicates()
{
    const QList<ShortcutBinding> bindings{
        binding(QStringLiteral("play"), QStringLiteral("Play or Pause"), QKeySequence(Qt::Key_Space)),
        binding(QStringLiteral("stop"), QStringLiteral("Stop Playback"), {}),
    };
    // Two cleared fields do not collide; the second command is honestly
    // unassigned and the banner stays away.
    QHash<QString, QString> overrides{{QStringLiteral("play"), QString{}}, {QStringLiteral("stop"), QString{}}};
    if (!shortcutProblems(bindings, overrides, {}, false).isEmpty())
        return false;

    // The default of one command is enough to collide with an override on the
    // other; the conflict has to name both, not only the field being edited.
    overrides.remove(QStringLiteral("play"));
    overrides.insert(QStringLiteral("stop"), QKeySequence(Qt::Key_Space).toString(QKeySequence::PortableText));
    const auto problems = shortcutProblems(bindings, overrides, {}, false);
    if (problems.size() != 1)
        return false;
    const auto &problem = problems.constFirst();
    return problem.kind == ShortcutProblemKind::DuplicateKey && problem.key == QKeySequence(Qt::Key_Space)
        && problem.bindingIds == QList<QString>{QStringLiteral("play"), QStringLiteral("stop")}
        && problem.message.contains(QStringLiteral("Play or Pause"))
        && problem.message.contains(QStringLiteral("Stop Playback"));
}

bool reportsRecallDuplicate()
{
    const QList<ShortcutBinding> bindings{
        binding(QStringLiteral("filter"), QStringLiteral("Filter Files"), QKeySequence(Qt::CTRL | Qt::Key_F)),
    };
    const auto recall = QKeySequence(Qt::CTRL | Qt::Key_F);
    const auto problems = shortcutProblems(bindings, {}, recall, true);
    if (problems.size() != 1 || problems.constFirst().kind != ShortcutProblemKind::RecallDuplicate)
        return false;
    // The same chord is fine while global recall is unavailable, and the table
    // itself has no conflict to report.
    return shortcutProblems(bindings, {}, recall, false).isEmpty();
}

} // namespace

bool roundTripsAppearance()
{
    // The two appearance choices are new, so a save followed by a load has to
    // hand them back rather than let a stale default overwrite the dialog.
    const QTemporaryDir temporary;
    if (!temporary.isValid())
        return false;
    const somium::Profile profile(temporary.path());
    auto preferences = profile.loadPreferences();
    preferences.motion = somium::MotionSetting::Reduced;
    preferences.language = QStringLiteral("zh_CN");
    preferences.themeId = QStringLiteral("system");
    if (!profile.savePreferences(preferences))
        return false;
    const auto loaded = profile.loadPreferences();
    return loaded.motion == somium::MotionSetting::Reduced && loaded.language == u"zh_CN"
        && loaded.themeId == u"system";
}

int main(int argc, char *argv[])
{
    QGuiApplication app(argc, argv);
    return resolvesDefaults() && reportsDuplicates() && reportsRecallDuplicate() && roundTripsAppearance() ? 0 : 1;
}
