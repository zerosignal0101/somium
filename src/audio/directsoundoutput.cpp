#include "audio/output.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTimer>

#include <windows.h>
#include <mmsystem.h>
#include <dsound.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace somium {
namespace {

using Microsoft::WRL::ComPtr;

constexpr int channelCount = 2;
constexpr DWORD frameBytes = channelCount * sizeof(qint16);
constexpr int bufferMilliseconds = 1000;
constexpr int queueMilliseconds = 120;
constexpr int prefillMilliseconds = 70;
constexpr int mixerDrainMilliseconds = 100;
constexpr int cursorTimeoutMilliseconds = 900;
constexpr int writeGuardMilliseconds = 2;

QString text(const char *message) { return QCoreApplication::translate("DirectSoundOutput", message); }

class DirectSoundOutput final : public AudioOutput
{
public:
    DirectSoundOutput()
    {
        routeTimer_.setInterval(500);
        QObject::connect(&routeTimer_, &QTimer::timeout, &routeTimer_, [this] {
            GUID current{};
            if (FAILED(GetDeviceID(&DSDEVID_DefaultPlayback, &current)))
                current = {};
            if (current != endpoint_ && routeChanged_)
                routeChanged_(true);
        });
    }

    ~DirectSoundOutput() override { reset(); }

    int start(int sourceRate, int, quint32, QString &error) override
    {
        reset();
        const auto hasEndpoint = SUCCEEDED(GetDeviceID(&DSDEVID_DefaultPlayback, &endpoint_));
        if (hasEndpoint)
            DirectSoundEnumerateW(findEndpointName, this);
        auto result = DirectSoundCreate8(hasEndpoint ? &endpoint_ : nullptr, device_.GetAddressOf(), nullptr);
        if (SUCCEEDED(result))
            result = device_->SetCooperativeLevel(GetDesktopWindow(), DSSCL_NORMAL);
        if (SUCCEEDED(result))
            result = openBuffer(sourceRate);
        if (FAILED(result)) {
            error = text("Could not open DirectSound on %1 (0x%2).")
                .arg(deviceName(), QString::number(static_cast<quint32>(result), 16).rightJustified(8, u'0'));
            reset();
            return 0;
        }
        routeTimer_.start();
        return rate_;
    }

    QString backendName() const override { return QStringLiteral("DirectSound"); }
    QString deviceName() const override
    {
        return (name_.isEmpty() ? text("Default render endpoint") : name_) + QStringLiteral(" · PCM 16-bit");
    }
    int channels() const override { return channelCount; }
    bool failed() const override { return FAILED(status_); }
    bool deviceInvalidated() const override { return status_ == DSERR_BUFFERLOST || status_ == DSERR_NODRIVER; }

    qint64 framesFree() const override
    {
        if (paused_ || !updatePosition())
            return 0;
        if (queuedBytes() == 0)
            return mixerDrained() ? queueBytes_ / frameBytes : 0;
        if (running_ && end_ < safeWrite_)
            return 0;
        return qMax<qint64>(0, queueBytes_ - queuedBytes()) / frameBytes;
    }

    qint64 queuedFrames() const override
    {
        updatePosition();
        return queuedBytes() / frameBytes;
    }

    bool drained() const override { return updatePosition() && queuedBytes() == 0 && mixerDrained(); }

    qint64 write(const float *samples, qint64 frames) override
    {
        if (frames < 0 || frames > outputBlockFrames || !buffer_ || failed())
            return -1;
        const auto count = qMin(frames, framesFree());
        if (!count)
            return failed() ? -1 : 0;

        if (started_ && queuedBytes() == 0 && !rewind())
            return -1;
        if (!transfer(static_cast<DWORD>(end_ % bufferBytes_), static_cast<DWORD>(count * frameBytes), samples))
            return -1;
        end_ += count * frameBytes;
        mixerDrainClock_.invalidate();
        if (!running_ && queuedBytes() >= prefillBytes_ && !play())
            return -1;
        return count;
    }

    void finish() override
    {
        if (buffer_ && !failed() && !paused_ && !running_ && queuedBytes() > 0)
            play();
    }

    void pause(bool paused) override
    {
        if (!buffer_ || failed() || paused == paused_)
            return;
        paused_ = paused;
        if (paused) {
            if (running_ && updatePosition() && check(buffer_->Stop()))
                running_ = false;
        } else if (started_ && queuedBytes() > 0) {
            play();
        }
    }

    void reset() override
    {
        routeTimer_.stop();
        if (buffer_)
            buffer_->Stop();
        buffer_.Reset();
        device_.Reset();
        endpoint_ = {};
        name_.clear();
        rate_ = 0;
        bufferBytes_ = queueBytes_ = prefillBytes_ = 0;
        lastPlay_ = 0;
        played_ = cleared_ = safeWrite_ = end_ = 0;
        mixerDrainClock_.invalidate();
        paused_ = running_ = started_ = false;
        status_ = S_OK;
    }

    void onRouteChanged(std::function<void(bool)> handler) override { routeChanged_ = std::move(handler); }

private:
    static BOOL CALLBACK findEndpointName(LPGUID id, LPCWSTR description, LPCWSTR, LPVOID data)
    {
        auto &self = *static_cast<DirectSoundOutput *>(data);
        if (!id || *id != self.endpoint_)
            return TRUE;
        self.name_ = QString::fromWCharArray(description);
        return FALSE;
    }

    HRESULT openBuffer(int sourceRate)
    {
        HRESULT result = DSERR_BADFORMAT;
        for (const int rate : {sourceRate, 48000, 44100}) {
            if (rate < DSBFREQUENCY_MIN || rate > DSBFREQUENCY_MAX)
                continue;
            WAVEFORMATEX format{};
            format.wFormatTag = WAVE_FORMAT_PCM;
            format.nChannels = channelCount;
            format.nSamplesPerSec = rate;
            format.nBlockAlign = frameBytes;
            format.nAvgBytesPerSec = rate * frameBytes;
            format.wBitsPerSample = 16;
            DSBUFFERDESC description{};
            description.dwSize = sizeof(description);
            description.dwFlags = DSBCAPS_LOCSOFTWARE | DSBCAPS_GLOBALFOCUS | DSBCAPS_GETCURRENTPOSITION2;
            description.dwBufferBytes = rate * bufferMilliseconds / 1000 * frameBytes;
            description.lpwfxFormat = &format;
            result = device_->CreateSoundBuffer(&description, buffer_.ReleaseAndGetAddressOf(), nullptr);
            if (SUCCEEDED(result)) {
                rate_ = rate;
                bufferBytes_ = description.dwBufferBytes;
                queueBytes_ = rate * queueMilliseconds / 1000 * frameBytes;
                prefillBytes_ = rate * prefillMilliseconds / 1000 * frameBytes;
                return transfer(0, bufferBytes_, nullptr) ? S_OK : status_;
            }
            if (result != DSERR_BADFORMAT && result != DSERR_UNSUPPORTED && result != DSERR_INVALIDPARAM)
                break;
        }
        return result;
    }

    bool check(HRESULT result) const
    {
        if (SUCCEEDED(result))
            return true;
        status_ = result;
        return false;
    }

    qint64 queuedBytes() const { return qMax<qint64>(0, end_ - played_); }

    bool mixerDrained() const
    {
        return !started_ || (mixerDrainClock_.isValid() && mixerDrainClock_.hasExpired(mixerDrainMilliseconds));
    }

    bool updatePosition() const
    {
        if (!buffer_ || failed())
            return false;
        if (!running_)
            return true;
        if (cursorClock_.elapsed() >= cursorTimeoutMilliseconds)
            return check(E_FAIL);

        DWORD playCursor = 0;
        DWORD writeCursor = 0;
        if (!check(buffer_->GetCurrentPosition(&playCursor, &writeCursor)))
            return false;
        cursorClock_.restart();
        playCursor -= playCursor % frameBytes;
        played_ += (playCursor + bufferBytes_ - lastPlay_) % bufferBytes_;
        lastPlay_ = playCursor;
        const auto lead = (writeCursor + bufferBytes_ - playCursor) % bufferBytes_;
        safeWrite_ = played_ + ((lead + frameBytes - 1) / frameBytes + rate_ * writeGuardMilliseconds / 1000) * frameBytes;
        if (queuedBytes() == 0 && !mixerDrainClock_.isValid())
            mixerDrainClock_.start();

        const auto consumed = qMin(played_, end_);
        if (consumed <= cleared_)
            return true;
        if (!transfer(static_cast<DWORD>(cleared_ % bufferBytes_), static_cast<DWORD>(consumed - cleared_), nullptr))
            return false;
        cleared_ = consumed;
        return true;
    }

    bool rewind()
    {
        if (!check(buffer_->Stop()) || !check(buffer_->SetCurrentPosition(0)))
            return false;
        running_ = started_ = false;
        lastPlay_ = 0;
        played_ = cleared_ = safeWrite_ = end_ = 0;
        return true;
    }

    bool play()
    {
        if (!check(buffer_->Play(0, 0, DSBPLAY_LOOPING)))
            return false;
        cursorClock_.start();
        running_ = started_ = true;
        return true;
    }

    bool transfer(DWORD offset, DWORD bytes, const float *samples) const
    {
        void *first = nullptr;
        void *second = nullptr;
        DWORD firstBytes = 0;
        DWORD secondBytes = 0;
        if (!check(buffer_->Lock(offset, bytes, &first, &firstBytes, &second, &secondBytes, 0)))
            return false;
        fill(first, firstBytes, samples);
        if (secondBytes)
            fill(second, secondBytes, samples ? samples + firstBytes / sizeof(qint16) : nullptr);
        return check(buffer_->Unlock(first, firstBytes, second, secondBytes));
    }

    static void fill(void *target, DWORD bytes, const float *samples)
    {
        if (!samples) {
            std::memset(target, 0, bytes);
            return;
        }
        auto *pcm = static_cast<qint16 *>(target);
        for (DWORD index = 0; index < bytes / sizeof(qint16); ++index)
            pcm[index] = static_cast<qint16>(std::lround(std::clamp(samples[index] * 32768.0f, -32768.0f, 32767.0f)));
    }

    ComPtr<IDirectSound8> device_;
    ComPtr<IDirectSoundBuffer> buffer_;
    GUID endpoint_{};
    QString name_;
    QTimer routeTimer_;
    std::function<void(bool)> routeChanged_;
    mutable QElapsedTimer cursorClock_;
    mutable QElapsedTimer mixerDrainClock_;
    mutable HRESULT status_ = S_OK;
    mutable DWORD lastPlay_ = 0;
    mutable qint64 played_ = 0;
    mutable qint64 safeWrite_ = 0;
    mutable qint64 cleared_ = 0;
    qint64 end_ = 0;
    DWORD bufferBytes_ = 0;
    qint64 queueBytes_ = 0;
    qint64 prefillBytes_ = 0;
    int rate_ = 0;
    bool paused_ = false;
    bool running_ = false;
    bool started_ = false;
};

} // namespace
} // namespace somium

extern "C" Q_DECL_EXPORT somium::AudioOutput *somium_create_output()
{
    return new somium::DirectSoundOutput;
}
