#pragma once

#include "audio/clippreset.h"
#include "audio/framerange.h"
#include "audio/pitchspeed.h"
#include "storage/preferences.h"

#include <QPromise>
#include <QStringList>

#include <functional>

class QFile;

namespace somium {

struct ClipExport
{
    QStringList paths;
    QString error;
};

void exportWaveClips(QPromise<ClipExport> &promise, const QString &source, const QString &directory,
                     const QStringList &names, const QList<FrameRange> &ranges, ClipPreset preset,
                     TagEncoding fallback = TagEncoding::Automatic, const QString &language = {},
                     PitchSpeedSettings pitchSpeed = {});

bool writeWaveAsset(QFile &stage, const QString &source, ClipPreset preset, TagEncoding fallback, const QString &language,
                    const std::function<bool()> &canceled, QString &error);

} // namespace somium
