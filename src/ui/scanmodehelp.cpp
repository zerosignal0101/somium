#include "ui/scanmodehelp.h"

#include <QCoreApplication>

namespace somium {
namespace {

QString translate(const char *text)
{
    return QCoreApplication::translate("ScanMode", text);
}

} // namespace

QString scanModeName(FolderScanMode mode)
{
    switch (mode) {
    case FolderScanMode::Detail: return translate("Detail");
    case FolderScanMode::Cache: return translate("Cache");
    case FolderScanMode::Bullet: return translate("Bullet");
    }
    return {};
}

QString scanModeSummary(FolderScanMode mode)
{
    switch (mode) {
    case FolderScanMode::Detail:
        return translate("Lists names and attributes first, then reads and caches tags in the background. "
                         "The default, and the one that fills the metadata panel.");
    case FolderScanMode::Cache:
        return translate("Opens the snapshot saved for this folder and recursion setting instead of reading "
                         "the disk. Refresh reads the folder from disk and updates the snapshot.");
    case FolderScanMode::Bullet:
        return translate("Reads names and filesystem attributes only and leaves tag parsing to the metadata "
                         "commands. Fastest for deep folders and network volumes.");
    }
    return {};
}

} // namespace somium
