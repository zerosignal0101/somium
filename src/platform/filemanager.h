#pragma once

#include <QString>
#include <QStringList>

class QObject;
class QMimeData;

namespace somium {

void showInFileManager(const QString &path, QObject *parent);
bool renameFile(const QString &source, const QString &destination, QString &error);
QMimeData *fileClipboardData(const QStringList &paths, bool move);
QStringList clipboardFiles(const QMimeData *data, bool &move);

} // namespace somium
