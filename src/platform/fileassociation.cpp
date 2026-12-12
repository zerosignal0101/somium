#include "platform/fileassociation.h"

#include "platform/fileiconids.h"

#include <QCoreApplication>
#include <QDir>

#include <string>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <shlobj.h>
#endif

namespace somium {
namespace {

#ifdef Q_OS_WIN

struct AudioType
{
    const char *suffix;      // without the leading dot
    const char *description; // Explorer's type name for this ProgID
    int icon;
};

// Each common extension gets a ProgID so Explorer can pick the matching icon.
// Close relatives share the icon of the family they belong to.
constexpr AudioType kAudioTypes[] = {
    {"mp3", "MP3 audio file", SOMIUM_ICON_MP3},
    {"flac", "FLAC audio file", SOMIUM_ICON_FLAC},
    {"wav", "Wave audio file", SOMIUM_ICON_WAV},
    {"wave", "Wave audio file", SOMIUM_ICON_WAV},
    {"bwf", "Broadcast Wave audio file", SOMIUM_ICON_WAV},
    {"rf64", "RF64 audio file", SOMIUM_ICON_WAV},
    {"bw64", "BW64 audio file", SOMIUM_ICON_WAV},
    {"ogg", "Ogg audio file", SOMIUM_ICON_OGG},
    {"opus", "Opus audio file", SOMIUM_ICON_OPUS},
    {"m4a", "MPEG-4 audio file", SOMIUM_ICON_M4A},
    {"aac", "AAC audio file", SOMIUM_ICON_AAC},
    {"wma", "Windows Media audio file", SOMIUM_ICON_WMA},
    {"ape", "Monkey's Audio file", SOMIUM_ICON_APE},
    {"aiff", "AIFF audio file", SOMIUM_ICON_AIFF},
    {"aif", "AIFF audio file", SOMIUM_ICON_AIFF},
    {"aifc", "AIFF-C audio file", SOMIUM_ICON_AIFF},
    {"mid", "MIDI file", SOMIUM_ICON_MIDI},
    {"midi", "MIDI file", SOMIUM_ICON_MIDI},
    {"dsf", "DSD audio file", SOMIUM_ICON_DSD},
    {"dff", "DSD audio file", SOMIUM_ICON_DSD},
    {"wv", "WavPack audio file", SOMIUM_ICON_AUDIO},
    {"tta", "True Audio file", SOMIUM_ICON_AUDIO},
    {"mod", "Tracker module", SOMIUM_ICON_MODULE},
    {"xm", "Tracker module", SOMIUM_ICON_MODULE},
    {"it", "Tracker module", SOMIUM_ICON_MODULE},
    {"s3m", "Tracker module", SOMIUM_ICON_MODULE},
    {"mp4", "MPEG-4 video", SOMIUM_ICON_VIDEO},
    {"mkv", "Matroska video", SOMIUM_ICON_VIDEO},
    {"webm", "WebM video", SOMIUM_ICON_VIDEO},
    {"rex", "ReCycle loop file", SOMIUM_ICON_AUDIO},
    {"rx2", "ReCycle loop file", SOMIUM_ICON_AUDIO},
};

const wchar_t *wide(const QString &value)
{
    return reinterpret_cast<const wchar_t *>(value.utf16());
}

QString classesPath(const QString &subKey)
{
    return QStringLiteral("Software\\Classes\\") + subKey;
}

bool openKey(HKEY root, const QString &path, REGSAM access, HKEY *key, QString *error)
{
    if (RegCreateKeyExW(root, wide(path), 0, nullptr, 0, access, nullptr, key, nullptr)
        == ERROR_SUCCESS)
        return true;
    if (error)
        *error = QStringLiteral("Could not open HKCU\\%1").arg(path);
    return false;
}

// Writes a string, default value when name is empty, and reports whether the
// stored data actually changed.
bool writeString(HKEY root, const QString &path, const QString &name, const QString &value,
                 bool *changed, QString *error)
{
    HKEY key = nullptr;
    if (!openKey(root, path, KEY_QUERY_VALUE | KEY_SET_VALUE, &key, error))
        return false;

    bool same = false;
    DWORD type = 0;
    DWORD size = 0;
    if (RegQueryValueExW(key, name.isEmpty() ? nullptr : wide(name), nullptr, &type, nullptr, &size)
        == ERROR_SUCCESS && type == REG_SZ && size >= sizeof(wchar_t)) {
        std::wstring data(size / sizeof(wchar_t), L'\0');
        if (RegQueryValueExW(key, name.isEmpty() ? nullptr : wide(name), nullptr, &type,
                             reinterpret_cast<BYTE *>(data.data()), &size) == ERROR_SUCCESS)
            same = QString::fromWCharArray(data.c_str()) == value;
    }

    bool ok = true;
    if (!same) {
        const auto bytes = DWORD((value.size() + 1) * sizeof(wchar_t));
        ok = RegSetValueExW(key, name.isEmpty() ? nullptr : wide(name), 0, REG_SZ,
                            reinterpret_cast<const BYTE *>(value.utf16()), bytes)
            == ERROR_SUCCESS;
        if (!ok && error)
            *error = QStringLiteral("Could not write HKCU\\%1\\%2").arg(path, name);
        if (ok && changed)
            *changed = true;
    }
    RegCloseKey(key);
    return ok;
}

// OpenWithProgids and SupportedTypes store marker values of type REG_NONE with
// no data. Those are invisible to QSettings, so they use the raw API.
bool writeMarker(HKEY root, const QString &path, const QString &name, bool *changed, QString *error)
{
    HKEY key = nullptr;
    if (!openKey(root, path, KEY_QUERY_VALUE | KEY_SET_VALUE, &key, error))
        return false;

    DWORD type = 0;
    DWORD size = 0;
    const bool exists = RegQueryValueExW(key, wide(name), nullptr, &type, nullptr, &size)
        == ERROR_SUCCESS && type == REG_NONE;
    bool ok = true;
    if (!exists) {
        ok = RegSetValueExW(key, wide(name), 0, REG_NONE, nullptr, 0) == ERROR_SUCCESS;
        if (!ok && error)
            *error = QStringLiteral("Could not write HKCU\\%1\\%2").arg(path, name);
        if (ok && changed)
            *changed = true;
    }
    RegCloseKey(key);
    return ok;
}

QString iconValue(int id)
{
    const auto executable = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
    return QStringLiteral("\"%1\",-%2").arg(executable).arg(id);
}

// Icon index 0 is the first icon group in the executable. A negative value
// would be read as a resource id, and -1 is reserved for counting icons.
QString applicationIconValue()
{
    const auto executable = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
    return QStringLiteral("\"%1\",0").arg(executable);
}

QString openCommand()
{
    const auto executable = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
    return QStringLiteral("\"%1\" \"%2\"").arg(executable, QStringLiteral("%1"));
}

#endif

} // namespace

bool registerFileTypes(QString *error)
{
#ifdef Q_OS_WIN
    const auto command = openCommand();
    bool changed = false;

    for (const auto &type : kAudioTypes) {
        const auto suffix = QString::fromLatin1(type.suffix);
        const auto progId = QStringLiteral("Somium.") + suffix;
        const auto progIdPath = classesPath(progId);

        if (!writeString(HKEY_CURRENT_USER, progIdPath, {}, QString::fromLatin1(type.description),
                         &changed, error)
            || !writeString(HKEY_CURRENT_USER, progIdPath + QStringLiteral("\\DefaultIcon"), {},
                            iconValue(type.icon), &changed, error)
            || !writeString(HKEY_CURRENT_USER, progIdPath + QStringLiteral("\\shell\\open\\command"),
                            {}, command, &changed, error))
            return false;

        if (!writeMarker(HKEY_CURRENT_USER, classesPath(QChar(u'.') + suffix) + QStringLiteral("\\OpenWithProgids"),
                         progId, &changed, error)
            || !writeMarker(HKEY_CURRENT_USER,
                            classesPath(QStringLiteral("Applications\\somium.exe\\SupportedTypes")),
                            QChar(u'.') + suffix, &changed, error))
            return false;

        if (!writeString(HKEY_CURRENT_USER, QStringLiteral("Software\\Somium\\Capabilities\\FileAssociations"),
                         QChar(u'.') + suffix, progId, &changed, error))
            return false;
    }

    // The "Open with -> Always" dialog creates this ProgID for the executable.
    // Point it at the generic audio tile so that association shows an icon too.
    const auto application = classesPath(QStringLiteral("Applications\\somium.exe"));
    if (!writeString(HKEY_CURRENT_USER, application, {}, QStringLiteral("Somium"), &changed, error)
        || !writeString(HKEY_CURRENT_USER, application + QStringLiteral("\\FriendlyAppName"), {},
                        QStringLiteral("Somium"), &changed, error)
        || !writeString(HKEY_CURRENT_USER, application + QStringLiteral("\\DefaultIcon"), {},
                        iconValue(SOMIUM_ICON_AUDIO), &changed, error)
        || !writeString(HKEY_CURRENT_USER, application + QStringLiteral("\\shell\\open\\command"), {},
                        command, &changed, error))
        return false;

    const auto capabilities = QStringLiteral("Software\\Somium\\Capabilities");
    if (!writeString(HKEY_CURRENT_USER, capabilities, QStringLiteral("ApplicationName"),
                     QStringLiteral("Somium"), &changed, error)
        || !writeString(HKEY_CURRENT_USER, capabilities, QStringLiteral("ApplicationDescription"),
                        QStringLiteral("Audio player"), &changed, error)
        || !writeString(HKEY_CURRENT_USER, capabilities, QStringLiteral("ApplicationIcon"),
                        applicationIconValue(), &changed, error)
        || !writeString(HKEY_CURRENT_USER, QStringLiteral("Software\\RegisteredApplications"),
                        QStringLiteral("Somium"), QStringLiteral("Software\\Somium\\Capabilities"),
                        &changed, error))
        return false;

    if (changed)
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return true;
#else
    Q_UNUSED(error)
    return true;
#endif
}

void setAppUserModelId()
{
#ifdef Q_OS_WIN
    SetCurrentProcessExplicitAppUserModelID(L"Somium.AudioPlayer");
#endif
}

} // namespace somium
