#pragma once

#include <QString>

#include <functional>
#include <memory>
#include <span>

class QFile;

namespace somium {

struct AudioStream;

enum class RecordingFormat { Wave, Flac };

struct RecordingTarget {
    QString directory;
    QString name;
    RecordingFormat format = RecordingFormat::Wave;
};

class RecordingEncoder
{
public:
    virtual ~RecordingEncoder() = default;
    virtual bool append(std::span<const float> samples, QString &error) = 0;
    virtual bool finalize(QString &error) = 0;
};

using OpenRecordingEncoder = RecordingEncoder *(*)(QFile &, const AudioStream &, RecordingFormat, QString &);

class PlaybackRecording
{
public:
    using Completion = std::function<void(QString path, QString error)>;

    PlaybackRecording(RecordingTarget target, AudioStream format, Completion completion);
    ~PlaybackRecording();

    bool append(std::span<const float> samples);
    void finish(QString warning = {});

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace somium
