#include "audio/output.h"

#include <QAudioDevice>
#include <QAudioSink>
#include <QCoreApplication>
#include <QMediaDevices>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

namespace somium {
namespace {

class QtOutput final : public AudioOutput
{
public:
    void setDevice(const QString &id) override { deviceId_ = id; }

    int start(int sourceRate, int sourceChannels, quint32 directSpeakerMask, QString &error) override
    {
        reset();
        const auto device = selectedDevice();
        if (device.isNull()) {
            error = deviceId_.isEmpty()
                ? QCoreApplication::translate("AudioOutput", "No default audio output is available.")
                : QCoreApplication::translate("AudioOutput", "The selected audio output is no longer available. "
                                                             "Choose another output device in Playback preferences.");
            return 0;
        }

        const auto preferred = device.preferredFormat();
        const auto directConfig = static_cast<QAudioFormat::ChannelConfig>(directSpeakerMask << 1);
        if (sourceChannels > 2 && directSpeakerMask <= 0x3ffff && std::popcount(directSpeakerMask) == sourceChannels
            && directConfig == device.channelConfiguration()) {
            QAudioFormat direct;
            direct.setChannelConfig(directConfig);
            for (const auto sampleType : {QAudioFormat::Float, preferred.sampleFormat()}) {
                direct.setSampleFormat(sampleType);
                for (const auto rate : {sourceRate, preferred.sampleRate()}) {
                    direct.setSampleRate(rate);
                    if (device.isFormatSupported(direct) && open(device, direct))
                        return rate;
                }
            }
        }

        QAudioFormat format;
        format.setSampleRate(sourceRate);
        format.setChannelCount(qMin(sourceChannels, 2));
        format.setSampleFormat(QAudioFormat::Float);
        if (!device.isFormatSupported(format)) {
            if (format.channelCount() == 1)
                format.setChannelCount(2);
            if (!device.isFormatSupported(format))
                format.setSampleRate(preferred.sampleRate());
            if (!device.isFormatSupported(format)) {
                format = preferred;
                if (format.channelCount() > 2)
                    format.setChannelCount(2);
            }
            if (!device.isFormatSupported(format)) {
                error = QCoreApplication::translate("AudioOutput", "%1 has no compatible mono or stereo format.")
                    .arg(device.description());
                return 0;
            }
        }

        if (!open(device, format)) {
            error = QCoreApplication::translate("AudioOutput", "Could not open audio output: %1").arg(device.description());
            return 0;
        }
        return format.sampleRate();
    }

    QString backendName() const override { return QStringLiteral("Qt Multimedia"); }
    QString deviceName() const override { return deviceName_; }
    int channels() const override { return format_.channelCount(); }
    qint64 framesFree() const override
    {
        return sink_ && format_.bytesPerFrame() > 0 ? sink_->bytesFree() / format_.bytesPerFrame() : 0;
    }

    qint64 queuedFrames() const override
    {
        if (!sink_ || drained())
            return 0;
        const auto processed = sink_->processedUSecs() * format_.sampleRate() / 1000000;
        return qMax<qint64>(0, submittedFrames_ - processed);
    }

    qint64 write(const float *samples, qint64 frames) override
    {
        if (!device_ || frames < 0 || frames > outputBlockFrames)
            return -1;
        const auto values = frames * format_.channelCount();
        const char *data = reinterpret_cast<const char *>(samples);
        auto *bytes = reinterpret_cast<char *>(buffer_.data());
        switch (format_.sampleFormat()) {
        case QAudioFormat::Float:
            break;
        case QAudioFormat::Int16: {
            for (qint64 index = 0; index < values; ++index) {
                const auto value = static_cast<qint16>(std::lround(std::clamp(samples[index] * 32768.0f, -32768.0f, 32767.0f)));
                std::memcpy(bytes + index * sizeof(value), &value, sizeof(value));
            }
            data = bytes;
            break;
        }
        case QAudioFormat::Int32: {
            auto *output = buffer_.data();
            for (qint64 index = 0; index < values; ++index)
                output[index] = static_cast<qint32>(std::llround(std::clamp(samples[index] * 2147483648.0, -2147483648.0, 2147483647.0)));
            data = bytes;
            break;
        }
        case QAudioFormat::UInt8:
            for (qint64 index = 0; index < values; ++index)
                bytes[index] = static_cast<char>(std::lround(std::clamp(samples[index] * 128.0f + 128.0f, 0.0f, 255.0f)));
            data = bytes;
            break;
        default: return -1;
        }
        const auto written = device_->write(data, frames * format_.bytesPerFrame());
        if (written < 0 || written % format_.bytesPerFrame() != 0)
            return -1;
        const auto accepted = written / format_.bytesPerFrame();
        submittedFrames_ += accepted;
        return accepted;
    }

    bool failed() const override
    {
        return sink_ && sink_->state() == QtAudio::StoppedState && sink_->error() != QtAudio::NoError;
    }

    bool drained() const override { return !sink_ || sink_->state() == QtAudio::IdleState; }
    void pause(bool paused) override
    {
        if (sink_)
            paused ? sink_->suspend() : sink_->resume();
    }

    void reset() override
    {
        device_ = nullptr;
        if (sink_)
            sink_->reset();
        sink_.reset();
        format_ = {};
        deviceName_.clear();
    }

    void onRouteChanged(std::function<void(bool reopen)> handler) override
    {
        QObject::connect(&devices_, &QMediaDevices::audioOutputsChanged, &devices_,
                         [handler = std::move(handler)] { handler(true); }, Qt::QueuedConnection);
    }

    // Qt identifies a device with the platform's own byte string, so the choice
    // is stored as its base64 form and decoded before the next comparison.
    static QList<AudioDevice> availableDevices()
    {
        const auto standard = QMediaDevices::defaultAudioOutput();
        QList<AudioDevice> devices{{QString{}, standard.isNull()
            ? QCoreApplication::translate("AudioOutput", "No audio output")
            : QCoreApplication::translate("AudioOutput", "Default output · %1").arg(standard.description())}};
        for (const auto &device : QMediaDevices::audioOutputs())
            devices.append({QString::fromLatin1(device.id().toBase64()), device.description()});
        return devices;
    }

private:
    QAudioDevice selectedDevice() const
    {
        if (deviceId_.isEmpty())
            return QMediaDevices::defaultAudioOutput();
        const auto wanted = QByteArray::fromBase64(deviceId_.toLatin1());
        for (const auto &device : QMediaDevices::audioOutputs()) {
            if (device.id() == wanted)
                return device;
        }
        return {};
    }

    bool open(const QAudioDevice &device, QAudioFormat format)
    {
        sink_ = std::make_unique<QAudioSink>(device, format);
        sink_->setBufferSize(format.bytesForDuration(22000));
        device_ = sink_->start();
        if (!device_ || sink_->error() != QtAudio::NoError) {
            reset();
            return false;
        }
        format_ = format;
        deviceName_ = device.description();
        submittedFrames_ = 0;
        if (format.sampleFormat() != QAudioFormat::Float)
            buffer_.resize(outputBlockFrames * format.channelCount());
        return true;
    }

    QMediaDevices devices_;
    std::unique_ptr<QAudioSink> sink_;
    QIODevice *device_ = nullptr;
    QAudioFormat format_;
    QString deviceId_;
    QString deviceName_;
    qint64 submittedFrames_ = 0;
    std::vector<qint32> buffer_;
};

} // namespace
} // namespace somium

extern "C" Q_DECL_EXPORT somium::AudioOutput *somium_create_output()
{
    return new somium::QtOutput;
}

extern "C" Q_DECL_EXPORT QList<somium::AudioDevice> somium_list_output_devices()
{
    return somium::QtOutput::availableDevices();
}
