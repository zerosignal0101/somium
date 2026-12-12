#include "audio/output.h"

#include <QCoreApplication>
#include <QSet>
#include <QStringList>

#include <alsa/asoundlib.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <memory>

namespace somium {
namespace {

constexpr std::array<unsigned int, 18> waveSpeakers{
    SND_CHMAP_FL, SND_CHMAP_FR, SND_CHMAP_FC, SND_CHMAP_LFE, SND_CHMAP_RL, SND_CHMAP_RR,
    SND_CHMAP_FLC, SND_CHMAP_FRC, SND_CHMAP_RC, SND_CHMAP_SL, SND_CHMAP_SR, SND_CHMAP_TC,
    SND_CHMAP_TFL, SND_CHMAP_TFC, SND_CHMAP_TFR, SND_CHMAP_TRL, SND_CHMAP_TRC, SND_CHMAP_TRR
};

QString text(const char *message) { return QCoreApplication::translate("AlsaOutput", message); }

// Hint strings are owned by ALSA's device-name enumeration.
QString takeHint(void *hint, const char *key)
{
    char *value = snd_device_name_get_hint(hint, key);
    const auto result = value ? QString::fromLocal8Bit(value) : QString{};
    std::free(value);
    return result;
}

// Every playback PCM the cards expose, as hw:card,device. These are the names
// that open hardware directly, so they lead the list.
void appendHardware(QList<AudioDevice> &devices, QSet<QString> &seen)
{
    int card = -1;
    while (snd_card_next(&card) == 0 && card >= 0) {
        char *name = nullptr;
        const auto cardName = snd_card_get_name(card, &name) == 0 && name ? QString::fromLocal8Bit(name) : QString{};
        std::free(name);
        const auto controlName = QByteArray("hw:") + QByteArray::number(card);
        snd_ctl_t *control = nullptr;
        if (snd_ctl_open(&control, controlName.constData(), 0) < 0)
            continue;
        int device = -1;
        while (snd_ctl_pcm_next_device(control, &device) == 0 && device >= 0) {
            snd_pcm_info_t *info;
            snd_pcm_info_alloca(&info);
            snd_pcm_info_set_device(info, device);
            snd_pcm_info_set_subdevice(info, 0);
            snd_pcm_info_set_stream(info, SND_PCM_STREAM_PLAYBACK);
            if (snd_ctl_pcm_info(control, info) < 0)
                continue;
            const auto pcm = QStringLiteral("hw:%1,%2").arg(card).arg(device);
            if (seen.contains(pcm))
                continue;
            seen.insert(pcm);
            QStringList parts;
            if (!cardName.isEmpty())
                parts.append(cardName);
            const auto deviceName = QString::fromLocal8Bit(snd_pcm_info_get_name(info));
            if (!deviceName.isEmpty())
                parts.append(deviceName);
            devices.append({pcm, parts.isEmpty() ? pcm : pcm + QStringLiteral(" · ") + parts.join(QStringLiteral(" · "))});
        }
        snd_ctl_close(control);
    }
}

// Named PCMs from the configuration: plugins such as default, pulse, pipewire
// and jack, plus any custom names a user has defined.
void appendHints(QList<AudioDevice> &devices, QSet<QString> &seen)
{
    void **hints = nullptr;
    if (snd_device_name_hint(-1, "pcm", &hints) != 0 || !hints)
        return;
    for (void **hint = hints; *hint; ++hint) {
        const auto name = takeHint(*hint, "NAME");
        if (name.isEmpty() || name.contains(QChar::Null) || seen.contains(name)
            || takeHint(*hint, "IOID") == QLatin1StringView("Input"))
            continue;
        seen.insert(name);
        auto description = takeHint(*hint, "DESC");
        description.replace(u'\n', u' ');
        description.replace(u'\t', u' ');
        description = description.simplified();
        devices.append({name, description.isEmpty() ? name : name + QStringLiteral(" · ") + description});
    }
    snd_device_name_free_hint(hints);
}

class AlsaOutput final : public AudioOutput
{
public:
    ~AlsaOutput() override { reset(); }

    void setDevice(const QString &device) override { device_ = device; }

    // Direct hardware PCMs come first because this backend opens hardware
    // without rate, format or channel conversion, then every named PCM the
    // configuration offers. The empty setting opens the first card, which is
    // what the leading entry names.
    static QList<AudioDevice> availableDevices()
    {
        QList<AudioDevice> devices;
        QSet<QString> seen;
        int card = -1;
        const auto firstCard = snd_card_next(&card) == 0 && card >= 0 ? card : -1;
        appendHardware(devices, seen);
        appendHints(devices, seen);
        devices.prepend({QString{}, firstCard >= 0 ? text("First hardware card · hw:%1").arg(firstCard)
                                                   : text("First hardware card")});
        return devices;
    }

    int start(int sourceRate, int sourceChannels, quint32 directSpeakerMask, QString &error) override
    {
        reset();
        name_ = device_;
        if (name_.isEmpty()) {
            int card = -1;
            if (snd_card_next(&card) < 0 || card < 0) {
                error = text("ALSA found no hardware cards. Enter a PCM name or choose another audio backend.");
                return 0;
            }
            name_ = QStringLiteral("hw:%1").arg(card);
        }
        const auto pcm = name_.toLocal8Bit();
        const int status = snd_pcm_open(&handle_, pcm.constData(), SND_PCM_STREAM_PLAYBACK,
            SND_PCM_NONBLOCK | SND_PCM_NO_AUTO_RESAMPLE | SND_PCM_NO_AUTO_CHANNELS | SND_PCM_NO_AUTO_FORMAT);
        if (status < 0) {
            error = text("Could not open ALSA PCM %1. %2").arg(name_, QString::fromLocal8Bit(snd_strerror(status)));
            return 0;
        }

        if (sourceChannels > 2 && (directSpeakerMask >> waveSpeakers.size()) == 0
            && std::popcount(directSpeakerMask) == sourceChannels
            && configure(sourceRate, sourceChannels, directSpeakerMask))
            return rate_;
        if ((sourceChannels == 1 && configure(sourceRate, 1, 0)) || configure(sourceRate, 2, 0))
            return rate_;

        error = text("ALSA PCM %1 has no supported playback format. Choose another PCM or audio backend.").arg(name_);
        reset();
        return 0;
    }

    QString backendName() const override { return QStringLiteral("ALSA"); }
    QString deviceName() const override { return name_ + QStringLiteral(" · ") + QString::fromLatin1(snd_pcm_format_name(format_)); }
    int channels() const override { return channels_; }
    bool canPause() const override { return canPause_ && !draining_; }
    bool failed() const override { return failed_; }
    bool drained() const override { return drained_; }

    qint64 framesFree() const override
    {
        if (paused_ || draining_ || drained_)
            return 0;
        const auto result = snd_pcm_avail_update(handle_);
        if (result >= 0)
            return result;
        if (!recover(result))
            return 0;
        return qMax<snd_pcm_sframes_t>(0, snd_pcm_avail_update(handle_));
    }

    qint64 queuedFrames() const override
    {
        if (paused_)
            return pausedFrames_;
        snd_pcm_sframes_t frames = 0;
        return snd_pcm_delay(handle_, &frames) < 0 ? 0 : qMax<qint64>(0, frames);
    }

    qint64 write(const float *samples, qint64 frames) override
    {
        if (frames < 0 || frames > outputBlockFrames || failed_)
            return -1;
        const void *data = samples;
        const auto values = frames * channels_;
        if (format_ == SND_PCM_FORMAT_S16) {
            for (qint64 index = 0; index < values; ++index)
                samples16_[index] = static_cast<qint16>(std::lround(std::clamp(samples[index] * 32768.0f, -32768.0f, 32767.0f)));
            data = samples16_.data();
        } else if (format_ == SND_PCM_FORMAT_S24 || format_ == SND_PCM_FORMAT_S24_3LE || format_ == SND_PCM_FORMAT_S24_3BE) {
            const bool packed = format_ != SND_PCM_FORMAT_S24;
            const bool littleEndian = format_ == SND_PCM_FORMAT_S24_3LE;
            for (qint64 index = 0; index < values; ++index) {
                const auto value = static_cast<qint32>(std::lround(
                    std::clamp(samples[index] * 8388608.0f, -8388608.0f, 8388607.0f)));
                if (!packed) {
                    samples32_[index] = value;
                } else {
                    auto *bytes = reinterpret_cast<quint8 *>(samples32_.data()) + index * 3;
                    const auto bits = static_cast<quint32>(value);
                    bytes[littleEndian ? 0 : 2] = static_cast<quint8>(bits);
                    bytes[1] = static_cast<quint8>(bits >> 8);
                    bytes[littleEndian ? 2 : 0] = static_cast<quint8>(bits >> 16);
                }
            }
            data = samples32_.data();
        } else if (format_ == SND_PCM_FORMAT_S32) {
            for (qint64 index = 0; index < values; ++index)
                samples32_[index] = static_cast<qint32>(std::llround(std::clamp(samples[index] * 2147483648.0,
                                                                            -2147483648.0, 2147483647.0)));
            data = samples32_.data();
        }
        const auto written = snd_pcm_writei(handle_, data, frames);
        if (written >= 0)
            return written;
        recover(written);
        return failed_ ? -1 : 0;
    }

    void finish() override
    {
        if (drained_)
            return;
        if (draining_) {
            const auto state = snd_pcm_state(handle_);
            if (state == SND_PCM_STATE_SETUP || state == SND_PCM_STATE_XRUN) {
                drained_ = true;
                return;
            }
            if (state == SND_PCM_STATE_DRAINING)
                return;
        }
        draining_ = true;
        const auto status = snd_pcm_drain(handle_);
        if (status == 0 || status == -EPIPE)
            drained_ = true;
        else if (status != -EAGAIN && status != -EINTR)
            failed_ = true;
    }

    void pause(bool paused) override
    {
        if (paused == paused_)
            return;
        const auto state = snd_pcm_state(handle_);
        if (paused)
            pausedFrames_ = queuedFrames();
        if (state == SND_PCM_STATE_RUNNING || state == SND_PCM_STATE_PAUSED) {
            if (snd_pcm_pause(handle_, paused) < 0)
                failed_ = true;
        }
        paused_ = paused;
    }

    void reset() override
    {
        if (handle_) {
            snd_pcm_drop(handle_);
            snd_pcm_close(handle_);
            handle_ = nullptr;
        }
        channels_ = rate_ = 0;
        canPause_ = failed_ = drained_ = draining_ = paused_ = false;
        pausedFrames_ = 0;
    }

    void onRouteChanged(std::function<void(bool)>) override {}

private:
    bool configure(int sourceRate, int channels, quint32 mask)
    {
        return configure(sourceRate, channels, mask, true) || configure(sourceRate, channels, mask, false);
    }

    bool configure(int sourceRate, int channels, quint32 mask, bool exactRate)
    {
        snd_pcm_hw_params_t *hardware;
        snd_pcm_hw_params_alloca(&hardware);
        constexpr auto packed24 = Q_BYTE_ORDER == Q_LITTLE_ENDIAN ? SND_PCM_FORMAT_S24_3LE : SND_PCM_FORMAT_S24_3BE;
        for (const auto format : {SND_PCM_FORMAT_FLOAT, SND_PCM_FORMAT_S32, SND_PCM_FORMAT_S24, packed24, SND_PCM_FORMAT_S16}) {
            if (snd_pcm_hw_params_any(handle_, hardware) < 0
                || snd_pcm_hw_params_set_access(handle_, hardware, SND_PCM_ACCESS_RW_INTERLEAVED) < 0
                || snd_pcm_hw_params_set_rate_resample(handle_, hardware, 0) < 0
                || snd_pcm_hw_params_set_format(handle_, hardware, format) < 0
                || snd_pcm_hw_params_set_channels(handle_, hardware, channels) < 0)
                continue;
            auto rate = static_cast<unsigned int>(sourceRate);
            unsigned int bufferTime = 22000;
            unsigned int periodTime = 5000;
            const auto rateStatus = exactRate ? snd_pcm_hw_params_set_rate(handle_, hardware, rate, 0)
                                              : snd_pcm_hw_params_set_rate_near(handle_, hardware, &rate, nullptr);
            if (rateStatus < 0
                || snd_pcm_hw_params_set_buffer_time_near(handle_, hardware, &bufferTime, nullptr) < 0
                || snd_pcm_hw_params_set_period_time_near(handle_, hardware, &periodTime, nullptr) < 0
                || snd_pcm_hw_params(handle_, hardware) < 0)
                continue;
            if (!configureChannelMap(channels, mask) || !configureSoftware()) {
                snd_pcm_hw_free(handle_);
                continue;
            }
            canPause_ = snd_pcm_hw_params_can_pause(hardware) > 0;
            channels_ = channels;
            rate_ = rate;
            format_ = format;
            return true;
        }
        return false;
    }

    bool configureSoftware() const
    {
        snd_pcm_sw_params_t *software;
        snd_pcm_sw_params_alloca(&software);
        snd_pcm_uframes_t buffer = 0;
        snd_pcm_uframes_t period = 0;
        return snd_pcm_get_params(handle_, &buffer, &period) >= 0
            && snd_pcm_sw_params_current(handle_, software) >= 0
            && snd_pcm_sw_params_set_start_threshold(handle_, software, qMin(buffer, period * 2)) >= 0
            && snd_pcm_sw_params(handle_, software) >= 0;
    }

    bool configureChannelMap(int channels, quint32 mask) const
    {
        if (!mask)
            return true;
        const auto release = [](snd_pcm_chmap_t *map) { std::free(map); };
        std::unique_ptr<snd_pcm_chmap_t, decltype(release)> desired(
            static_cast<snd_pcm_chmap_t *>(std::malloc(sizeof(snd_pcm_chmap_t) + channels * sizeof(unsigned int))), release);
        if (!desired)
            return false;
        desired->channels = channels;
        auto *position = desired->pos;
        for (size_t bit = 0; bit < waveSpeakers.size(); ++bit) {
            if (mask & (quint32{1} << bit))
                *position++ = waveSpeakers[bit];
        }
        std::unique_ptr<snd_pcm_chmap_t, decltype(release)> active(snd_pcm_get_chmap(handle_), release);
        if (active && active->channels == desired->channels
            && std::equal(desired->pos, desired->pos + channels, active->pos))
            return true;
        return snd_pcm_set_chmap(handle_, desired.get()) == 0;
    }

    bool recover(int error) const
    {
        if (error == -EAGAIN || error == -EINTR)
            return false;
        if (error == -ESTRPIPE) {
            const auto result = snd_pcm_resume(handle_);
            if (result == -EAGAIN)
                return false;
            if (result == 0)
                return true;
        }
        if ((error == -EPIPE || error == -ESTRPIPE) && snd_pcm_prepare(handle_) == 0)
            return true;
        failed_ = true;
        return false;
    }

    snd_pcm_t *handle_ = nullptr;
    QString device_;
    QString name_;
    int rate_ = 0;
    int channels_ = 0;
    snd_pcm_format_t format_ = SND_PCM_FORMAT_UNKNOWN;
    bool canPause_ = false;
    bool paused_ = false;
    mutable bool failed_ = false;
    bool draining_ = false;
    bool drained_ = false;
    qint64 pausedFrames_ = 0;
    std::array<qint16, maxAudioChannels * outputBlockFrames> samples16_;
    std::array<qint32, maxAudioChannels * outputBlockFrames> samples32_;
};

} // namespace
} // namespace somium

extern "C" Q_DECL_EXPORT somium::AudioOutput *somium_create_output()
{
    return new somium::AlsaOutput;
}

extern "C" Q_DECL_EXPORT QList<somium::AudioDevice> somium_list_output_devices()
{
    return somium::AlsaOutput::availableDevices();
}
