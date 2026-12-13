#include "audio/asiodrivers.h"
#include "audio/output.h"

#include <QCoreApplication>
#include <QTimer>

#include <windows.h>
#include <objbase.h>
#include <wrl/client.h>

#ifndef _MSC_VER
#pragma pack(push, 4)
#endif
#include <iasiodrv.h>
#ifndef _MSC_VER
#pragma pack(pop)
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>
#include <vector>

namespace somium {
namespace {

using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;

constexpr qint64 nanosecondsPerSecond = 1000000000;
// ASIOInt32 spelled through the SDK's own type: 2.3.5 changed it from long to
// int32_t, and MSVC treats those as different types.
constexpr ASIOInt32 maxPeriodFrames = 65536;

QString text(const char *message) { return QCoreApplication::translate("AsioOutput", message); }

qint64 now()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
}

struct SampleFormat
{
    int bytes = 0;
    int bits = 0;
    bool bigEndian = false;
    bool floatingPoint = false;

    static SampleFormat from(ASIOSampleType type)
    {
        const bool bigEndian = type < ASIOSTInt16LSB;
        switch (bigEndian ? type : type - ASIOSTInt16LSB) {
        case ASIOSTInt16MSB:   return {2, 16, bigEndian};
        case ASIOSTInt24MSB:   return {3, 24, bigEndian};
        case ASIOSTInt32MSB:   return {4, 32, bigEndian};
        case ASIOSTFloat32MSB: return {4, 32, bigEndian, true};
        case ASIOSTFloat64MSB: return {8, 64, bigEndian, true};
        case ASIOSTInt32MSB16: return {4, 16, bigEndian};
        case ASIOSTInt32MSB18: return {4, 18, bigEndian};
        case ASIOSTInt32MSB20: return {4, 20, bigEndian};
        case ASIOSTInt32MSB24: return {4, 24, bigEndian};
        default:              return {};
        }
    }

    void store(unsigned char *target, float sample) const
    {
        quint64 value = 0;
        if (floatingPoint) {
            value = bytes == 4 ? std::bit_cast<quint32>(sample) : std::bit_cast<quint64>(double(sample));
        } else {
            const auto scale = double(quint64{1} << (bits - 1));
            value = static_cast<quint64>(std::llround(std::clamp(sample * scale, -scale, scale - 1)));
        }
        for (int byte = 0; byte < bytes; ++byte) {
            const auto offset = bigEndian ? bytes - byte - 1 : byte;
            target[offset] = static_cast<unsigned char>(value >> (byte * 8));
        }
    }
};

class AsioOutput final : public AudioOutput
{
public:
    AsioOutput()
    {
        routeTimer_.setInterval(125);
        QObject::connect(&routeTimer_, &QTimer::timeout, &routeTimer_, [this] {
            if (reopen_.exchange(false, std::memory_order_acq_rel)) {
                if (routeChanged_)
                    routeChanged_(true);
                return;
            }
            if (latencyChanged_.exchange(false, std::memory_order_acq_rel))
                updateLatency();
            if (running_ && !failed() && now() - lastCallback_.load(std::memory_order_relaxed) > callbackTimeout_)
                invalidated_.store(true, std::memory_order_release);
        });
    }

    ~AsioOutput() override
    {
        reset();
        if (comInitialized_)
            CoUninitialize();
    }

    void setDevice(const QString &name) override { requestedDriver_ = name; }

    // Registered drivers come from the ASIO key in the registry, which is where
    // each driver's installer puts its CLSID and description.
    static QList<AudioDevice> availableDevices()
    {
        QList<AudioDevice> devices{{QString{}, text("First available driver")}};
        const auto registry = asioDriverRegistry();
        for (const auto &driver : registry.childGroups())
            devices.append({driver, asioDriverDescription(registry, driver)});
        return devices;
    }

    int start(int sourceRate, int, quint32, QString &error) override
    {
        // A seek, a loop-region change, or a monitor switch restarts the
        // stream while the device, rate, and layout stay the same. Disposing
        // of the driver there forces a full COM re-initialisation, and
        // interfaces ramp a freshly started stream back in from silence, so
        // moving the playhead faded the new position up instead of jumping to
        // it. Keep the driver running and drop only the queued audio; the
        // next write() then continues the ring at the new position.
        // The driver may keep its own rate when it refuses the source rate, so
        // compare the request with what the open stream was asked for.
        if (sourceRate == openedSourceRate_ && discardQueuedAudio())
            return rate_;

        reset();
        if (!comInitialized_) {
            const auto status = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            comInitialized_ = SUCCEEDED(status);
            if (FAILED(status) && status != RPC_E_CHANGED_MODE) {
                error = text("Could not initialize Windows audio driver access.");
                return 0;
            }
        }

        auto registry = asioDriverRegistry();
        auto drivers = registry.childGroups();
        if (!requestedDriver_.isEmpty()) {
            const auto requested = std::find_if(drivers.cbegin(), drivers.cend(), [this](const QString &name) {
                return name.compare(requestedDriver_, Qt::CaseInsensitive) == 0;
            });
            if (requested == drivers.cend()) {
                error = text("ASIO driver %1 is unavailable. Select an installed driver in Playback preferences.").arg(requestedDriver_);
                return 0;
            }
            drivers = QStringList{*requested};
        }
        if (drivers.isEmpty()) {
            error = text("No ASIO driver is installed for this Windows architecture.");
            return 0;
        }

        auto *expected = static_cast<AsioOutput *>(nullptr);
        if (!active_.compare_exchange_strong(expected, this)) {
            error = text("Another ASIO stream is active.");
            return 0;
        }
        for (const auto &name : drivers) {
            const auto clsid = registry.value(name + QStringLiteral("/CLSID")).toString();
            deviceName_ = asioDriverDescription(registry, name);
            if (openDriver(clsid, sourceRate, error)) {
                routeTimer_.start();
                return rate_;
            }
            closeDriver();
        }
        reset();
        return 0;
    }

    QString backendName() const override { return QStringLiteral("ASIO"); }
    QString deviceName() const override { return deviceName_; }
    int channels() const override { return channels_; }
    bool failed() const override { return startFailed_ || deviceInvalidated(); }
    bool deviceInvalidated() const override { return invalidated_.load(std::memory_order_acquire); }

    qint64 framesFree() const override
    {
        return paused_.load(std::memory_order_relaxed) || failed() ? 0 : qMax<qint64>(0, capacity_ - pending());
    }

    qint64 queuedFrames() const override
    {
        return paused_.load(std::memory_order_relaxed) ? pausedFrames_ : pending() + downstreamFrames();
    }

    qint64 write(const float *samples, qint64 frames) override
    {
        if (!driver_ || frames < 0 || frames > outputBlockFrames || failed())
            return -1;
        const auto count = qMin(frames, framesFree());
        if (count <= 0)
            return 0;
        const auto tail = written_.load(std::memory_order_relaxed);
        const auto offset = tail % capacity_;
        const auto contiguous = qMin(count, capacity_ - offset);
        std::copy_n(samples, contiguous * channels_, ring_.data() + offset * channels_);
        std::copy_n(samples + contiguous * channels_, (count - contiguous) * channels_, ring_.data());
        written_.store(tail + count, std::memory_order_release);
        if (!running_ && pending() >= prefill_)
            play();
        return startFailed_ ? -1 : count;
    }

    bool drained() const override { return queuedFrames() == 0 && !failed(); }

    void finish() override
    {
        if (driver_ && !failed() && !paused_.load(std::memory_order_relaxed) && !running_ && pending() > 0)
            play();
    }

    void pause(bool paused) override
    {
        paused_.store(paused, std::memory_order_release);
        if (paused)
            pausedFrames_ = pending() + downstreamFrames();
    }

    void reset() override
    {
        routeTimer_.stop();
        closeDriver();
        auto *expected = this;
        active_.compare_exchange_strong(expected, nullptr);
        invalidated_ = reopen_ = latencyChanged_ = paused_ = false;
        discardRequested_.store(false, std::memory_order_release);
        driverReset_.store(false, std::memory_order_release);
        consumed_ = written_ = 0;
        lastCallback_ = outputDeadline_ = 0;
        outputLatency_ = 0;
        pausedFrames_ = capacity_ = prefill_ = 0;
        rate_ = channels_ = 0;
        openedSourceRate_ = 0;
        startFailed_ = false;
        deviceName_.clear();
    }

    void onRouteChanged(std::function<void(bool)> handler) override { routeChanged_ = std::move(handler); }

private:
    bool openDriver(const QString &id, int sourceRate, QString &error)
    {
        reopen_ = latencyChanged_ = false;
        CLSID clsid{};
        auto status = CLSIDFromString(reinterpret_cast<LPCOLESTR>(id.utf16()), &clsid);
        if (SUCCEEDED(status))
            status = CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, clsid,
                                      reinterpret_cast<void **>(driver_.GetAddressOf()));
        if (FAILED(status)) {
            error = text("Could not load ASIO driver %1 (0x%2). Reinstall the driver for this Windows architecture.")
                .arg(deviceName_, QString::number(static_cast<quint32>(status), 16).rightJustified(8, u'0'));
            return false;
        }
        if (!driver_->init(GetDesktopWindow())) {
            char reason[124]{};
            driver_->getErrorMessage(reason);
            reason[sizeof(reason) - 1] = '\0';
            error = text("Could not initialize ASIO driver %1. %2").arg(deviceName_, QString::fromLocal8Bit(reason));
            return false;
        }
        ASIOInt32 inputs = 0;
        ASIOInt32 outputs = 0;
        if (driver_->getChannels(&inputs, &outputs) != ASE_OK || outputs < 1) {
            error = text("ASIO driver %1 has no playback channels.").arg(deviceName_);
            return false;
        }
        ASIOSampleRate currentRate = 0;
        if (driver_->getSampleRate(&currentRate) != ASE_OK)
            currentRate = 0;
        if (sourceRate != currentRate && driver_->canSampleRate(sourceRate) == ASE_OK
            && driver_->setSampleRate(sourceRate) == ASE_OK) {
            if (driver_->getSampleRate(&currentRate) != ASE_OK)
                currentRate = sourceRate;
        }
        if (!std::isfinite(currentRate) || currentRate < 1000 || currentRate > 768000) {
            error = text("ASIO driver %1 did not provide a usable sample rate. Check its clock and sample rate.").arg(deviceName_);
            return false;
        }
        rate_ = static_cast<int>(std::lround(currentRate));
        channels_ = static_cast<int>(qMin<ASIOInt32>(outputs, 2));
        if (!openBuffers()) {
            error = text("Could not prepare ASIO playback buffers on %1. Check the driver's output format and buffer size.").arg(deviceName_);
            return false;
        }
        openedSourceRate_ = sourceRate;
        return true;
    }

    bool openBuffers()
    {
        ASIOInt32 minimum = 0;
        ASIOInt32 maximum = 0;
        ASIOInt32 granularity = 0;
        if (driver_->getBufferSize(&minimum, &maximum, &period_, &granularity) != ASE_OK
            || period_ < qMax<ASIOInt32>(minimum, 1) || period_ > qMin(maximum, maxPeriodFrames))
            return false;

        for (int channel = 0; channel < channels_; ++channel) {
            ASIOChannelInfo info{};
            info.channel = channel;
            if (driver_->getChannelInfo(&info) != ASE_OK)
                return false;
            formats_[channel] = SampleFormat::from(info.type);
            if (formats_[channel].bytes == 0)
                return false;
            buffers_[channel] = {ASIOFalse, channel, {}};
        }
        if (driver_->createBuffers(buffers_.data(), channels_, period_, &callbacks_) != ASE_OK)
            return false;
        buffersReady_ = true;
        for (int channel = 0; channel < channels_; ++channel) {
            for (auto *buffer : buffers_[channel].buffers) {
                if (!buffer)
                    return false;
                std::memset(buffer, 0, period_ * formats_[channel].bytes);
            }
        }
        prefill_ = qMax<qint64>(period_ * 2, rate_ / 200);
        capacity_ = qMax<qint64>(outputBlockFrames, prefill_ + period_);
        ring_.resize(capacity_ * channels_);
        signalOutputReady_ = driver_->outputReady() == ASE_OK;
        updateLatency();
        callbackTimeout_ = qMax(nanosecondsPerSecond / 2, period_ * 4 * nanosecondsPerSecond / rate_);
        return true;
    }

    void closeDriver()
    {
        processing_.store(false, std::memory_order_release);
        if (running_)
            driver_->stop();
        if (buffersReady_)
            driver_->disposeBuffers();
        running_ = buffersReady_ = false;
        driver_.Reset();
    }

    void updateLatency()
    {
        ASIOInt32 input = 0;
        ASIOInt32 output = 0;
        const qint64 frames = driver_->getLatencies(&input, &output) == ASE_OK && output >= 0 && output <= rate_ * 10
            ? output : qint64(period_) * 2;
        outputLatency_.store(frames, std::memory_order_relaxed);
    }

    // Drop every queued frame while the driver keeps running. The callback is
    // the only thread that advances the ring head, so it performs the reset
    // between two buffers. Waiting for that acknowledgement guarantees the
    // write that follows lands at the new position instead of racing the
    // buffer being filled with the previous audio.
    bool discardQueuedAudio()
    {
        if (!driver_ || !buffersReady_ || rate_ <= 0 || failed()
            || driverReset_.load(std::memory_order_acquire))
            return false;
        if (!processing_.load(std::memory_order_acquire)) {
            consumed_ = written_ = 0;
            outputDeadline_ = 0;
            pausedFrames_ = 0;
            return true;
        }
        discardRequested_.store(true, std::memory_order_release);
        const auto deadline = now() + period_ * 3 * nanosecondsPerSecond / rate_ + 5000000;
        while (discardRequested_.load(std::memory_order_acquire) && now() < deadline)
            std::this_thread::sleep_for(std::chrono::microseconds(250));
        // Without a live callback the driver would replay its last buffer, so
        // report failure and let the caller reopen it.
        return !discardRequested_.load(std::memory_order_acquire);
    }

    void play()
    {
        lastCallback_.store(now(), std::memory_order_relaxed);
        processing_.store(true, std::memory_order_release);
        running_ = driver_->start() == ASE_OK;
        if (!running_) {
            processing_.store(false, std::memory_order_release);
            driver_->stop();
            startFailed_ = true;
        }
    }

    qint64 pending() const
    {
        const auto head = consumed_.load(std::memory_order_acquire);
        return written_.load(std::memory_order_relaxed) - head;
    }

    qint64 downstreamFrames() const
    {
        const auto head = consumed_.load(std::memory_order_acquire);
        const auto remaining = qMax<qint64>(0, outputDeadline_.load(std::memory_order_relaxed) - now());
        return qMin(head, (remaining * rate_ + nanosecondsPerSecond - 1) / nanosecondsPerSecond);
    }

    void process(ASIOInt32 index)
    {
        if (!processing_.load(std::memory_order_acquire) || (index != 0 && index != 1))
            return;
        const auto timestamp = now();
        lastCallback_.store(timestamp, std::memory_order_relaxed);
        if (discardRequested_.load(std::memory_order_acquire)) {
            consumed_.store(0, std::memory_order_release);
            written_.store(0, std::memory_order_release);
            outputDeadline_.store(0, std::memory_order_relaxed);
            discardRequested_.store(false, std::memory_order_release);
        }
        const auto head = consumed_.load(std::memory_order_relaxed);
        const auto tail = written_.load(std::memory_order_acquire);
        const auto count = paused_.load(std::memory_order_acquire) ? 0 : qMin<qint64>(period_, tail - head);
        const auto first = head % capacity_;
        for (int channel = 0; channel < channels_; ++channel) {
            auto *target = static_cast<unsigned char *>(buffers_[channel].buffers[index]);
            const auto &format = formats_[channel];
            auto offset = first;
            for (qint64 frame = 0; frame < count; ++frame) {
                const auto sample = ring_[offset * channels_ + channel];
                format.store(target + frame * format.bytes, sample);
                if (++offset == capacity_)
                    offset = 0;
            }
            std::memset(target + count * format.bytes, 0, (period_ - count) * format.bytes);
        }
        if (signalOutputReady_)
            driver_->outputReady();
        if (count > 0) {
            const auto duration = (outputLatency_.load(std::memory_order_relaxed) + count) * nanosecondsPerSecond / rate_;
            outputDeadline_.store(timestamp + duration, std::memory_order_relaxed);
            consumed_.store(head + count, std::memory_order_release);
        }
    }

    static void bufferSwitch(ASIOInt32 index, ASIOBool)
    {
        if (auto *output = active_.load(std::memory_order_acquire))
            output->process(index);
    }

    static void sampleRateChanged(ASIOSampleRate)
    {
        if (auto *output = active_.load(std::memory_order_acquire)) {
            output->driverReset_.store(true, std::memory_order_release);
            output->reopen_.store(true, std::memory_order_release);
        }
    }

    static ASIOInt32 message(ASIOInt32 selector, ASIOInt32 value, void *, double *)
    {
        const auto handled = [](ASIOInt32 command) {
            return command == kAsioResetRequest || command == kAsioResyncRequest
                || command == kAsioLatenciesChanged || command == kAsioEngineVersion;
        };
        if (selector == kAsioSelectorSupported)
            return handled(value);
        if (selector == kAsioEngineVersion)
            return 2;
        if (auto *output = active_.load(std::memory_order_acquire)) {
            if (selector == kAsioLatenciesChanged)
                output->latencyChanged_.store(true, std::memory_order_release);
            else if (selector == kAsioResetRequest || selector == kAsioResyncRequest) {
                // The driver asked for a fresh stream, so an in-place restart
                // must not reuse the current one.
                output->driverReset_.store(true, std::memory_order_release);
                output->reopen_.store(true, std::memory_order_release);
            }
        }
        return handled(selector);
    }

    static_assert(std::atomic<qint64>::is_always_lock_free);
    static_assert(std::atomic<bool>::is_always_lock_free);
    static_assert(std::atomic<AsioOutput *>::is_always_lock_free);
    static inline std::atomic<AsioOutput *> active_{nullptr};
    ComPtr<IASIO> driver_;
    ASIOCallbacks callbacks_{bufferSwitch, sampleRateChanged, message, nullptr};
    std::array<ASIOBufferInfo, 2> buffers_{};
    std::array<SampleFormat, 2> formats_{};
    std::vector<float> ring_;
    QTimer routeTimer_;
    std::function<void(bool)> routeChanged_;
    QString requestedDriver_;
    QString deviceName_;
    std::atomic<qint64> consumed_{0};
    std::atomic<qint64> written_{0};
    std::atomic<qint64> outputDeadline_{0};
    std::atomic<qint64> lastCallback_{0};
    std::atomic<qint64> outputLatency_{0};
    std::atomic<bool> processing_{false};
    std::atomic<bool> paused_{false};
    std::atomic<bool> invalidated_{false};
    std::atomic<bool> reopen_{false};
    std::atomic<bool> latencyChanged_{false};
    std::atomic<bool> discardRequested_{false};
    std::atomic<bool> driverReset_{false};
    qint64 pausedFrames_ = 0;
    qint64 prefill_ = 0;
    qint64 capacity_ = 0;
    qint64 callbackTimeout_ = 0;
    int rate_ = 0;
    int openedSourceRate_ = 0;
    int channels_ = 0;
    ASIOInt32 period_ = 0;
    bool comInitialized_ = false;
    bool buffersReady_ = false;
    bool running_ = false;
    bool startFailed_ = false;
    bool signalOutputReady_ = false;
};

} // namespace
} // namespace somium

extern "C" Q_DECL_EXPORT somium::AudioOutput *somium_create_output()
{
    return new somium::AsioOutput;
}

extern "C" Q_DECL_EXPORT QList<somium::AudioDevice> somium_list_output_devices()
{
    return somium::AsioOutput::availableDevices();
}
