#include "audio/output.h"

#include <QCoreApplication>
#include <QTimer>

#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <propsys.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

namespace somium {
namespace {

using Microsoft::WRL::ComPtr;

constexpr GUID pcmSubtype{1, 0, 0x0010, {0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}};
constexpr GUID floatSubtype{3, 0, 0x0010, {0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}};
constexpr PROPERTYKEY deviceFriendlyName{{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
constexpr REFERENCE_TIME ticksPerSecond = 10000000;
constexpr REFERENCE_TIME targetDuration = 200000;

QString text(const char *message) { return QCoreApplication::translate("WasapiOutput", message); }

struct FreeComMemory {
    void operator()(void *value) const { CoTaskMemFree(value); }
};

struct Format
{
    DWORD rate = 0;
    DWORD mask = 0;
    WORD channels = 0;
    WORD bits = 0;
    WORD validBits = 0;
    bool floatingPoint = false;

    bool operator==(const Format &) const = default;

    WAVEFORMATEXTENSIBLE wave() const
    {
        WAVEFORMATEXTENSIBLE result{};
        result.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
        result.Format.nChannels = channels;
        result.Format.nSamplesPerSec = rate;
        result.Format.nBlockAlign = channels * (bits / 8);
        result.Format.nAvgBytesPerSec = rate * result.Format.nBlockAlign;
        result.Format.wBitsPerSample = bits;
        result.Format.cbSize = sizeof(result) - sizeof(result.Format);
        result.Samples.wValidBitsPerSample = validBits;
        result.dwChannelMask = mask;
        result.SubFormat = floatingPoint ? floatSubtype : pcmSubtype;
        return result;
    }
};

Format readFormat(const WAVEFORMATEX &wave)
{
    Format result{wave.nSamplesPerSec, 0, wave.nChannels, wave.wBitsPerSample, wave.wBitsPerSample};
    switch (wave.wFormatTag) {
    case WAVE_FORMAT_IEEE_FLOAT:
        result.floatingPoint = true;
        break;
    case WAVE_FORMAT_PCM:
        break;
    case WAVE_FORMAT_EXTENSIBLE: {
        if (wave.cbSize < sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))
            return {};
        const auto &extended = reinterpret_cast<const WAVEFORMATEXTENSIBLE &>(wave);
        if (extended.SubFormat != pcmSubtype && extended.SubFormat != floatSubtype)
            return {};
        result.floatingPoint = extended.SubFormat == floatSubtype;
        result.mask = extended.dwChannelMask;
        result.validBits = extended.Samples.wValidBitsPerSample;
        break;
    }
    default:
        return {};
    }
    if (result.bits < 16 || result.bits > 32 || result.bits % 8 || !result.validBits || result.validBits > result.bits
        || (result.floatingPoint && (result.bits != 32 || result.validBits != 32)))
        return {};
    return result;
}

class EndpointNotification final : public IMMNotificationClient
{
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **result) override
    {
        if (!result)
            return E_POINTER;
        *result = nullptr;
        if (id != __uuidof(IMMNotificationClient) && id != __uuidof(IUnknown))
            return E_NOINTERFACE;
        *result = static_cast<IMMNotificationClient *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const auto count = --references_;
        if (!count)
            delete this;
        return count;
    }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override
    {
        if (flow == eRender && role == eConsole)
            changed_.store(true, std::memory_order_release);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }

    bool takeChange() { return changed_.exchange(false, std::memory_order_acq_rel); }

private:
    std::atomic<ULONG> references_{1};
    std::atomic<bool> changed_{false};
};

class WasapiOutput final : public AudioOutput
{
public:
    WasapiOutput()
    {
        routeTimer_.setInterval(150);
        QObject::connect(&routeTimer_, &QTimer::timeout, &routeTimer_, [this] {
            if (notifications_ && notifications_->takeChange() && routeChanged_)
                routeChanged_(true);
        });
    }

    ~WasapiOutput() override
    {
        reset();
        if (comInitialized_)
            CoUninitialize();
    }

    void setExclusive(bool exclusive) override { exclusive_ = exclusive; }

    // The endpoint id is the Windows device interface path. Listing is a plain
    // COM enumeration and opens no stream.
    void setDevice(const QString &id) override { deviceId_ = id; }

    static QList<AudioDevice> availableDevices()
    {
        QList<AudioDevice> devices;
        const auto initialized = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
        ComPtr<IMMDeviceEnumerator> enumerator;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(enumerator.GetAddressOf())))) {
            if (initialized)
                CoUninitialize();
            return devices;
        }
        QString defaultName;
        ComPtr<IMMDevice> standard;
        if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, standard.GetAddressOf())))
            defaultName = endpointName(standard.Get());
        devices.append({QString{}, defaultName.isEmpty() ? text("Default render endpoint")
                                                         : text("Default endpoint · %1").arg(defaultName)});
        ComPtr<IMMDeviceCollection> collection;
        if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, collection.GetAddressOf()))) {
            UINT count = 0;
            if (SUCCEEDED(collection->GetCount(&count))) {
                for (UINT index = 0; index < count; ++index) {
                    ComPtr<IMMDevice> endpoint;
                    LPWSTR id = nullptr;
                    if (FAILED(collection->Item(index, endpoint.GetAddressOf()))
                        || FAILED(endpoint->GetId(&id)) || !id)
                        continue;
                    devices.append({QString::fromWCharArray(id), endpointName(endpoint.Get())});
                    CoTaskMemFree(id);
                }
            }
        }
        if (initialized)
            CoUninitialize();
        return devices;
    }

    int start(int sourceRate, int sourceChannels, quint32 directMask, QString &error) override
    {
        reset();
        HRESULT result = S_OK;
        if (!comInitialized_) {
            result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            comInitialized_ = SUCCEEDED(result);
        }
        if (SUCCEEDED(result))
            result = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(enumerator_.GetAddressOf()));
        if (SUCCEEDED(result) && !deviceId_.isEmpty()
            && FAILED(enumerator_->GetDevice(reinterpret_cast<LPCWSTR>(deviceId_.utf16()), endpoint_.GetAddressOf()))) {
            error = text("The selected WASAPI endpoint is unavailable. Choose another output device in Playback preferences.");
            reset();
            return 0;
        }
        if (SUCCEEDED(result) && !endpoint_.Get())
            result = enumerator_->GetDefaultAudioEndpoint(eRender, eConsole, endpoint_.GetAddressOf());
        if (SUCCEEDED(result))
            name_ = readEndpointName();
        if (SUCCEEDED(result))
            result = activate();
        if (FAILED(result))
            return openError(result, sourceRate, error);

        result = negotiate(sourceRate, sourceChannels, directMask);
        if (FAILED(result))
            return openError(result, sourceRate, error);

        notifications_.Attach(new EndpointNotification);
        if (SUCCEEDED(enumerator_->RegisterEndpointNotificationCallback(notifications_.Get())))
            routeTimer_.start();
        else
            notifications_.Reset();
        return format_.rate;
    }

    QString backendName() const override
    {
        return exclusive_ ? text("WASAPI exclusive") : text("WASAPI shared");
    }

    QString deviceName() const override
    {
        auto description = name_ + QStringLiteral(" · ")
            + (format_.floatingPoint ? text("Float32") : text("PCM %1-bit").arg(format_.validBits));
        if (channels_ != format_.channels)
            description += QStringLiteral(" · ") + text("front pair of %1-channel endpoint").arg(format_.channels);
        return description;
    }

    int channels() const override { return channels_; }
    qint64 framesFree() const override
    {
        if (paused_)
            return 0;
        const auto queued = padding();
        return failed() ? 0 : bufferFrames_ - queued;
    }
    qint64 queuedFrames() const override { return padding(); }
    bool failed() const override { return FAILED(status_); }
    bool deviceInvalidated() const override
    {
        return status_ == AUDCLNT_E_DEVICE_INVALIDATED || status_ == AUDCLNT_E_RESOURCES_INVALIDATED;
    }
    bool drained() const override { return !failed() && padding() == 0; }

    qint64 write(const float *samples, qint64 frames) override
    {
        if (!renderer_ || frames < 0 || frames > outputBlockFrames || failed())
            return -1;
        const auto accepted = qMin(frames, framesFree());
        if (accepted <= 0)
            return failed() ? -1 : 0;

        BYTE *target = nullptr;
        const auto count = static_cast<UINT32>(accepted);
        const auto result = renderer_->GetBuffer(count, &target);
        if (result == AUDCLNT_E_BUFFER_ERROR || result == AUDCLNT_E_BUFFER_TOO_LARGE)
            return 0;
        if (!check(result))
            return -1;
        storeSamples(target, samples, count);
        if (!check(renderer_->ReleaseBuffer(count, 0)))
            return -1;
        lastPadding_ = qMin(bufferFrames_, lastPadding_ + count);
        if (!running_ && !paused_)
            startClient();
        return accepted;
    }

    void pause(bool paused) override
    {
        if (!client_ || paused == paused_)
            return;
        paused_ = paused;
        if (paused && running_) {
            if (check(client_->Stop()))
                running_ = false;
        } else if (!paused && padding() > 0) {
            startClient();
        }
    }

    void reset() override
    {
        routeTimer_.stop();
        if (notifications_)
            enumerator_->UnregisterEndpointNotificationCallback(notifications_.Get());
        notifications_.Reset();
        if (running_)
            client_->Stop();
        renderer_.Reset();
        client_.Reset();
        endpoint_.Reset();
        enumerator_.Reset();
        bufferFrames_ = lastPadding_ = 0;
        channels_ = 0;
        paused_ = running_ = false;
        status_ = S_OK;
        format_ = {};
        name_.clear();
    }

    void onRouteChanged(std::function<void(bool)> handler) override { routeChanged_ = std::move(handler); }

private:
    HRESULT activate()
    {
        client_.Reset();
        return endpoint_->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                   reinterpret_cast<void **>(client_.GetAddressOf()));
    }

    static QString endpointName(IMMDevice *endpoint)
    {
        if (!endpoint)
            return {};
        ComPtr<IPropertyStore> store;
        if (SUCCEEDED(endpoint->OpenPropertyStore(STGM_READ, store.GetAddressOf()))) {
            PROPVARIANT value{};
            const auto status = store->GetValue(deviceFriendlyName, &value);
            const auto name = SUCCEEDED(status) && value.vt == VT_LPWSTR ? QString::fromWCharArray(value.pwszVal) : QString{};
            PropVariantClear(&value);
            if (!name.isEmpty())
                return name;
        }
        return {};
    }

    QString readEndpointName() const
    {
        const auto name = endpointName(endpoint_.Get());
        return name.isEmpty() ? text("Default render endpoint") : name;
    }

    int openError(HRESULT result, int sourceRate, QString &error)
    {
        const auto code = QString::number(static_cast<quint32>(result), 16).rightJustified(8, u'0');
        error = text("Could not open %1 on %2 (0x%3).")
            .arg(backendName(), name_.isEmpty() ? text("the default render endpoint") : name_, code);
        if (result == HRESULT_FROM_WIN32(ERROR_NOT_FOUND))
            error += u' ' + text("Select an active default output device in Windows sound settings.");
        else if (result == AUDCLNT_E_DEVICE_IN_USE)
            error += u' ' + text("Release the endpoint in the other application or choose shared mode.");
        else if (result == AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED)
            error += u' ' + text("Enable exclusive access for the endpoint or choose shared mode.");
        else if (result == AUDCLNT_E_UNSUPPORTED_FORMAT)
            error += u' ' + text("No supported route was found for the source at %1 Hz. Try another endpoint or shared mode.").arg(sourceRate);
        reset();
        return 0;
    }

    HRESULT negotiate(int sourceRate, int sourceChannels, quint32 directMask)
    {
        const auto mode = exclusive_ ? AUDCLNT_SHAREMODE_EXCLUSIVE : AUDCLNT_SHAREMODE_SHARED;
        WAVEFORMATEX *native = nullptr;
        const auto nativeStatus = client_->GetMixFormat(&native);
        const std::unique_ptr<WAVEFORMATEX, FreeComMemory> nativeFormat(native);
        const auto mix = SUCCEEDED(nativeStatus) && nativeFormat ? readFormat(*nativeFormat) : Format{};
        if (!exclusive_ && !mix.rate)
            return FAILED(nativeStatus) ? nativeStatus : AUDCLNT_E_UNSUPPORTED_FORMAT;

        if (!exclusive_ && mix.channels > 2 && mix.channels <= maxAudioChannels
            && (mix.mask & 3) == 3 && std::popcount(mix.mask) == mix.channels) {
            const auto result = initialize(mode, *nativeFormat);
            if (SUCCEEDED(result)) {
                format_ = mix;
                channels_ = (sourceChannels == mix.channels && directMask == mix.mask) ? mix.channels : 2;
                return S_OK;
            }
            if (result != AUDCLNT_E_UNSUPPORTED_FORMAT)
                return result;
        }

        std::vector<Format> formats;
        const auto add = [&](Format format) {
            if (format.rate && std::find(formats.cbegin(), formats.cend(), format) == formats.cend())
                formats.push_back(format);
        };
        const auto addLayout = [&](WORD channels, DWORD mask) {
            const auto rates = exclusive_ ? std::vector<DWORD>{static_cast<DWORD>(sourceRate), mix.rate, 48000, 44100, 96000}
                                          : std::vector<DWORD>{mix.rate};
            for (const auto rate : rates) {
                add({rate, mask, channels, 32, 32, true});
                if (mix.channels == channels && (!mix.mask || mix.mask == mask))
                    add({rate, mask, channels, mix.bits, mix.validBits, mix.floatingPoint});
                if (exclusive_) {
                    add({rate, mask, channels, 32, 32, false});
                    add({rate, mask, channels, 32, 24, false});
                    add({rate, mask, channels, 24, 24, false});
                    add({rate, mask, channels, 16, 16, false});
                }
            }
        };
        if (sourceChannels > 2 && directMask <= 0x3ffff && std::popcount(directMask) == sourceChannels
            && (exclusive_ || (mix.channels == sourceChannels && mix.mask == directMask)))
            addLayout(static_cast<WORD>(sourceChannels), directMask);
        if (sourceChannels == 1)
            addLayout(1, 0x4);
        addLayout(2, 0x3);
        addLayout(1, 0x4);

        for (const auto &format : formats) {
            auto wave = format.wave();
            HRESULT result = AUDCLNT_E_UNSUPPORTED_FORMAT;
            if (format.channels <= 2) {
                auto legacy = wave.Format;
                legacy.wFormatTag = format.floatingPoint ? WAVE_FORMAT_IEEE_FLOAT : WAVE_FORMAT_PCM;
                legacy.cbSize = 0;
                if (format.bits == format.validBits)
                    result = tryFormat(mode, legacy);
            }
            if (result == AUDCLNT_E_UNSUPPORTED_FORMAT)
                result = tryFormat(mode, wave.Format);
            if (SUCCEEDED(result)) {
                format_ = format;
                channels_ = format.channels;
                return S_OK;
            }
            if (result != AUDCLNT_E_UNSUPPORTED_FORMAT)
                return result;
        }
        return AUDCLNT_E_UNSUPPORTED_FORMAT;
    }

    HRESULT tryFormat(AUDCLNT_SHAREMODE mode, const WAVEFORMATEX &format)
    {
        WAVEFORMATEX *closest = nullptr;
        const auto result = client_->IsFormatSupported(mode, &format, exclusive_ ? nullptr : &closest);
        CoTaskMemFree(closest);
        if (result == S_FALSE)
            return AUDCLNT_E_UNSUPPORTED_FORMAT;
        return result == S_OK ? initialize(mode, format) : result;
    }

    HRESULT initialize(AUDCLNT_SHAREMODE mode, const WAVEFORMATEX &format)
    {
        REFERENCE_TIME minimum = 0;
        if (exclusive_)
            client_->GetDevicePeriod(nullptr, &minimum);
        const auto duration = qMax(targetDuration, minimum * 2);
        const DWORD flags = exclusive_ ? 0 : AUDCLNT_STREAMFLAGS_NOPERSIST;
        auto result = client_->Initialize(mode, flags, duration, 0, &format, nullptr);
        if (result == AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED && exclusive_) {
            UINT32 alignedFrames = 0;
            result = client_->GetBufferSize(&alignedFrames);
            if (SUCCEEDED(result))
                result = activate();
            if (SUCCEEDED(result)) {
                const auto aligned = (ticksPerSecond * alignedFrames + format.nSamplesPerSec / 2) / format.nSamplesPerSec;
                result = client_->Initialize(mode, flags, aligned, 0, &format, nullptr);
            }
        }
        if (result == AUDCLNT_E_UNSUPPORTED_FORMAT) {
            const auto reactivated = activate();
            return FAILED(reactivated) ? reactivated : result;
        }
        if (SUCCEEDED(result))
            result = client_->GetBufferSize(&bufferFrames_);
        if (SUCCEEDED(result))
            result = client_->GetService(IID_PPV_ARGS(renderer_.GetAddressOf()));
        return result;
    }

    bool check(HRESULT result) const
    {
        if (SUCCEEDED(result))
            return true;
        status_ = result;
        return false;
    }

    qint64 padding() const
    {
        UINT32 current = 0;
        if (!client_ || failed() || !check(client_->GetCurrentPadding(&current)))
            return lastPadding_;
        lastPadding_ = qMin(bufferFrames_, current);
        return lastPadding_;
    }

    void startClient()
    {
        if (check(client_->Start()))
            running_ = true;
    }

    void storeSamples(BYTE *target, const float *samples, UINT32 frames) const
    {
        if (channels_ != format_.channels) {
            const auto frameBytes = format_.channels * (format_.bits / 8);
            std::memset(target, 0, frames * frameBytes);
            for (UINT32 frame = 0; frame < frames; ++frame) {
                auto *front = target + frame * frameBytes;
                storeInterleaved(front, samples + frame * channels_, channels_);
            }
            return;
        }
        storeInterleaved(target, samples, frames * channels_);
    }

    void storeInterleaved(BYTE *target, const float *samples, UINT32 count) const
    {
        if (format_.floatingPoint) {
            std::memcpy(target, samples, count * sizeof(float));
            return;
        }
        const auto width = format_.bits / 8;
        const auto scale = double(quint64{1} << (format_.validBits - 1));
        for (UINT32 index = 0; index < count; ++index) {
            const auto sample = std::llround(std::clamp(samples[index] * scale, -scale, scale - 1));
            const auto bits = static_cast<quint32>(sample) << (format_.bits - format_.validBits);
            for (int byte = 0; byte < width; ++byte)
                *target++ = static_cast<BYTE>(bits >> (byte * 8));
        }
    }

    ComPtr<IMMDeviceEnumerator> enumerator_;
    ComPtr<IMMDevice> endpoint_;
    ComPtr<IAudioClient> client_;
    ComPtr<IAudioRenderClient> renderer_;
    ComPtr<EndpointNotification> notifications_;
    QTimer routeTimer_;
    std::function<void(bool)> routeChanged_;
    Format format_;
    QString deviceId_;
    QString name_;
    int channels_ = 0;
    UINT32 bufferFrames_ = 0;
    mutable UINT32 lastPadding_ = 0;
    mutable HRESULT status_ = S_OK;
    bool comInitialized_ = false;
    bool exclusive_ = false;
    bool paused_ = false;
    bool running_ = false;
};

} // namespace
} // namespace somium

extern "C" Q_DECL_EXPORT somium::AudioOutput *somium_create_output()
{
    return new somium::WasapiOutput;
}

extern "C" Q_DECL_EXPORT QList<somium::AudioDevice> somium_list_output_devices()
{
    return somium::WasapiOutput::availableDevices();
}
