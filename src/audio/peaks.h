#pragma once

#include "audio/framerange.h"

#include <QList>
#include <QPromise>
#include <QString>

#include <limits>

namespace somium {

struct Peak
{
    float low = std::numeric_limits<float>::infinity();
    float high = -std::numeric_limits<float>::infinity();
    float rms = 0.0f;
};

struct WaveformPeaks
{
    QList<Peak> ranges;
    int channels = 0;
    int bins = 0;
    qint64 duration = 0;
    int sampleRate = 0;
    FrameRange frames;
    qint64 framesPerBin = 0;
};

void extractPeaks(QPromise<WaveformPeaks> &promise, const QString &path, const QString &directory);
void extractDetailPeaks(QPromise<WaveformPeaks> &promise, const QString &path, FrameRange range);
void snapWaveformPoints(QPromise<QList<qint64>> &promise, const QString &path, QList<qint64> points, WaveformSnap mode);

} // namespace somium
