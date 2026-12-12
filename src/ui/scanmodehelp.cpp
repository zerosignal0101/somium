#include "ui/scanmodehelp.h"

#include <QCoreApplication>

namespace somium {
namespace {

struct ScanModeText {
    Q_DECLARE_TR_FUNCTIONS(ScanMode)
};

} // namespace

QString scanModeName(FolderScanMode mode)
{
    switch (mode) {
    case FolderScanMode::Detail: return ScanModeText::tr("Detail");
    case FolderScanMode::Cache: return ScanModeText::tr("Cache");
    case FolderScanMode::Bullet: return ScanModeText::tr("Bullet");
    }
    return {};
}

QString scanModeSummary(FolderScanMode mode)
{
    switch (mode) {
    case FolderScanMode::Detail:
        return ScanModeText::tr("Lists names and attributes first, then reads and caches tags in the background. "
                         "The default, and the one that fills the metadata panel.");
    case FolderScanMode::Cache:
        return ScanModeText::tr("Opens the snapshot saved for this folder and recursion setting instead of reading "
                         "the disk. Refresh reads the folder from disk and updates the snapshot.");
    case FolderScanMode::Bullet:
        return ScanModeText::tr("Reads names and filesystem attributes only and leaves tag parsing to the metadata "
                         "commands. Fastest for deep folders and network volumes.");
    }
    return {};
}

} // namespace somium
