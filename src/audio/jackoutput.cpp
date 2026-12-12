#include "audio/output.h"

#include <QCoreApplication>
#include <QSet>
#include <QStringList>
#include <QTimer>

#include <jack/jack.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>

namespace somium {
namespace {

QString text(const char *message) { return QCoreApplication::translate("JackOutput", message); }

class JackOutput final : public AudioOutput
{
public:
    JackOutput()
    {
        routeTimer_.setInterval(200);
        QObject::connect(&routeTimer_, &QTimer::timeout, &routeTimer_, [this] {
            if (failed())
                return;
            if (jack_get_sample_rate(client_) != static_cast<jack_nframes_t>(rate_)) {
                if (routeChanged_)
                    routeChanged_(true);
            } else {
                updateRoute();
            }
        });
    }

    ~JackOutput() override { reset(); }

    // The choice is the first playback port, conventionally a numbered port of
    // a client's playback bank, and the right channel follows it.
    void setDevice(const QString &port) override { device_ = port; }

    static QList<AudioDevice> availableDevices()
    {
        QList<AudioDevice> devices{{QString{}, text("First physical playback ports")}};
        jack_status_t status{};
        auto *client = jack_client_open("Somium Devices", JackNoStartServer, &status);
        if (!client)
            return devices;
        QSet<QByteArray> seen;
        const auto append = [&devices, &seen](const char **ports) {
            for (auto **port = ports; port && *port; ++port) {
                if (seen.contains(QByteArray(*port)))
                    continue;
                seen.insert(QByteArray(*port));
                devices.append({QString::fromLocal8Bit(*port), QString::fromLocal8Bit(*port)});
            }
        };
        if (const char **physical = jack_get_ports(client, nullptr, JACK_DEFAULT_AUDIO_TYPE, JackPortIsPhysical | JackPortIsInput)) {
            append(physical);
            jack_free(physical);
        }
        if (const char **inputs = jack_get_ports(client, nullptr, JACK_DEFAULT_AUDIO_TYPE, JackPortIsInput)) {
            append(inputs);
            jack_free(inputs);
        }
        jack_client_close(client);
        return devices;
    }

    int start(int, int, quint32, QString &error) override
    {
        reset();
        jack_status_t status{};
        client_ = jack_client_open("Somium", JackNoStartServer, &status);
        if (!client_) {
            error = text("Could not connect to JACK. Start a JACK server or choose another audio backend.");
            return 0;
        }

        const auto destinations = device_.isEmpty() ? physicalDestinations() : selectedDestinations(device_.toLocal8Bit());

        rate_ = jack_get_sample_rate(client_);
        channels_ = destinations[0].isEmpty() || !destinations[1].isEmpty() ? 2 : 1;
        if (previousChannels_ > 0)
            channels_ = previousChannels_;
        if (!openPorts(previousChannels_ > 0 ? connections_ : destinations)) {
            error = text("Could not open Somium's JACK playback ports.");
            reset();
            return 0;
        }
        updateRoute();
        routeTimer_.start();
        return rate_;
    }

    QString backendName() const override { return QStringLiteral("JACK"); }
    QString deviceName() const override { return route_; }
    int channels() const override { return channels_; }
    bool failed() const override { return shutdown_.load(std::memory_order_relaxed); }

    qint64 framesFree() const override
    {
        const auto period = jack_get_buffer_size(client_);
        const auto desired = std::min<std::uint64_t>(capacity, std::max<std::uint64_t>(outputBlockFrames, 2ull * period));
        return qMax<qint64>(0, static_cast<qint64>(desired) - pending());
    }

    qint64 queuedFrames() const override
    {
        if (paused_.load(std::memory_order_relaxed))
            return pausedFrames_;
        return pending() + outputDelay();
    }

    qint64 write(const float *samples, qint64 frames) override
    {
        if (frames < 0 || frames > outputBlockFrames || failed())
            return -1;
        const auto tail = written_.load(std::memory_order_relaxed);
        const auto accepted = qMin(frames, capacity - pending());
        const auto offset = tail % capacity;
        const auto contiguous = qMin<qint64>(accepted, capacity - offset);
        std::copy_n(samples, contiguous * channels_, samples_.data() + offset * channels_);
        std::copy_n(samples + contiguous * channels_, (accepted - contiguous) * channels_, samples_.data());
        written_.store(tail + accepted, std::memory_order_release);
        return accepted;
    }

    bool drained() const override { return pending() == 0 && outputDelay() == 0; }

    void pause(bool paused) override
    {
        paused_.store(paused, std::memory_order_release);
        if (paused)
            pausedFrames_ = pending() + outputDelay();
    }

    void reset() override
    {
        routeTimer_.stop();
        if (client_) {
            if (portsReady_ && !failed())
                connections_ = playbackConnections();
            if (failed()) {
                previousChannels_ = 0;
                connections_ = {};
            } else if (portsReady_)
                previousChannels_ = channels_;
            jack_client_close(client_);
            client_ = nullptr;
        }
        rate_ = channels_ = 0;
        shutdown_ = paused_ = false;
        written_ = consumed_ = 0;
        playUntil_ = 0;
        downstreamLatency_ = 0;
        pausedFrames_ = 0;
        route_.clear();
        ports_.fill(nullptr);
        portsReady_ = false;
    }

    void onRouteChanged(std::function<void(bool)> handler) override { routeChanged_ = std::move(handler); }

private:
    std::array<QList<QByteArray>, 2> physicalDestinations()
    {
        std::array<QList<QByteArray>, 2> destinations;
        if (const char **ports = jack_get_ports(client_, nullptr, JACK_DEFAULT_AUDIO_TYPE, JackPortIsPhysical | JackPortIsInput)) {
            for (int channel = 0; channel < 2 && ports[channel]; ++channel)
                destinations[channel].append(ports[channel]);
            jack_free(ports);
        }
        return destinations;
    }

    std::array<QList<QByteArray>, 2> selectedDestinations(const QByteArray &port) const
    {
        std::array<QList<QByteArray>, 2> destinations;
        destinations[0].append(port);
        if (const auto next = nextPort(port); !next.isEmpty())
            destinations[1].append(next);
        return destinations;
    }

    // A numbered playback bank names its channels with a trailing number, so
    // the right channel is the next name in that bank when the server has it.
    QByteArray nextPort(const QByteArray &port) const
    {
        auto digits = port.size();
        while (digits > 0 && std::isdigit(static_cast<unsigned char>(port.at(digits - 1))))
            --digits;
        bool numbered = false;
        const auto number = port.mid(digits).toInt(&numbered);
        if (!numbered)
            return {};
        const auto next = port.left(digits)
            + QByteArray::number(number + 1).rightJustified(port.size() - digits, '0');
        bool exists = false;
        if (const char **ports = jack_get_ports(client_, nullptr, JACK_DEFAULT_AUDIO_TYPE, JackPortIsInput)) {
            for (auto **name = ports; name && *name; ++name)
                exists = exists || next == *name;
            jack_free(ports);
        }
        return exists ? next : QByteArray{};
    }

    bool openPorts(const std::array<QList<QByteArray>, 2> &destinations)
    {
        for (int channel = 0; channel < channels_; ++channel) {
            ports_[channel] = jack_port_register(client_, channel == 0 ? "out_1" : "out_2",
                                                   JACK_DEFAULT_AUDIO_TYPE, JackPortIsOutput, 0);
            if (!ports_[channel])
                return false;
        }
        jack_on_shutdown(client_, [](void *data) {
            static_cast<JackOutput *>(data)->shutdown_.store(true, std::memory_order_relaxed);
        }, this);
        const auto processCallback = [](jack_nframes_t frames, void *data) {
            static_cast<JackOutput *>(data)->process(frames);
            return 0;
        };
        if (jack_set_process_callback(client_, processCallback, this) != 0 || jack_activate(client_) != 0)
            return false;
        for (int channel = 0; channel < channels_; ++channel) {
            for (const auto &destination : destinations[channel])
                jack_connect(client_, jack_port_name(ports_[channel]), destination.constData());
        }
        portsReady_ = !failed();
        return portsReady_;
    }

    std::array<QList<QByteArray>, 2> playbackConnections() const
    {
        std::array<QList<QByteArray>, 2> result;
        for (int channel = 0; channel < channels_; ++channel) {
            auto **names = jack_port_get_all_connections(client_, ports_[channel]);
            if (!names)
                continue;
            for (const char **name = names; *name; ++name)
                result[channel].append(*name);
            jack_free(names);
        }
        return result;
    }

    void updateRoute()
    {
        QStringList destinations;
        jack_nframes_t latency = 0;
        const auto connections = playbackConnections();
        for (int channel = 0; channel < channels_; ++channel) {
            if (connections[channel].isEmpty())
                continue;
            jack_latency_range_t range{};
            jack_port_get_latency_range(ports_[channel], JackPlaybackLatency, &range);
            latency = qMax(latency, range.max);
            for (const auto &name : connections[channel])
                destinations.append(QString::fromLocal8Bit(name));
        }
        downstreamLatency_.store(latency, std::memory_order_relaxed);
        destinations.removeDuplicates();
        const auto route = destinations.isEmpty() ? text("No connected playback ports")
                                                  : destinations.join(QStringLiteral(", "));
        if (route == route_)
            return;
        const bool initial = route_.isEmpty();
        route_ = route;
        if (!initial && routeChanged_)
            routeChanged_(false);
    }

    qint64 pending() const
    {
        const auto consumed = consumed_.load(std::memory_order_acquire);
        return written_.load(std::memory_order_acquire) - consumed;
    }

    qint64 outputDelay() const
    {
        if (consumed_.load(std::memory_order_acquire) == 0)
            return 0;
        const auto end = playUntil_.load(std::memory_order_relaxed);
        return qMax<qint64>(0, static_cast<std::int32_t>(end - jack_frame_time(client_)));
    }

    void process(jack_nframes_t frames)
    {
        const auto head = consumed_.load(std::memory_order_relaxed);
        const auto tail = written_.load(std::memory_order_acquire);
        const auto count = paused_.load(std::memory_order_acquire) ? 0u
            : static_cast<jack_nframes_t>(std::min<std::uint64_t>(frames, tail - head));
        for (int channel = 0; channel < channels_; ++channel) {
            auto *output = static_cast<jack_default_audio_sample_t *>(jack_port_get_buffer(ports_[channel], frames));
            for (jack_nframes_t frame = 0; frame < count; ++frame)
                output[frame] = samples_[((head + frame) % capacity) * channels_ + channel];
            std::fill(output + count, output + frames, 0.0f);
        }
        if (count > 0) {
            const auto latency = downstreamLatency_.load(std::memory_order_relaxed);
            playUntil_.store(jack_last_frame_time(client_) + count + latency, std::memory_order_relaxed);
            consumed_.store(head + count, std::memory_order_release);
        }
    }

    static constexpr qint64 capacity = 16384;
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
    static_assert(std::atomic<jack_nframes_t>::is_always_lock_free);
    static_assert(std::atomic<bool>::is_always_lock_free);
    std::array<float, capacity * 2> samples_;
    std::array<jack_port_t *, 2> ports_{};
    std::atomic<std::uint64_t> written_{0};
    std::atomic<std::uint64_t> consumed_{0};
    std::atomic<jack_nframes_t> playUntil_{0};
    std::atomic<jack_nframes_t> downstreamLatency_{0};
    std::atomic<bool> paused_{false};
    std::atomic<bool> shutdown_{false};
    jack_client_t *client_ = nullptr;
    QString device_;
    int rate_ = 0;
    int channels_ = 0;
    int previousChannels_ = 0;
    bool portsReady_ = false;
    qint64 pausedFrames_ = 0;
    std::array<QList<QByteArray>, 2> connections_;
    QString route_;
    QTimer routeTimer_;
    std::function<void(bool)> routeChanged_;
};

} // namespace
} // namespace somium

extern "C" Q_DECL_EXPORT somium::AudioOutput *somium_create_output()
{
    return new somium::JackOutput;
}

extern "C" Q_DECL_EXPORT QList<somium::AudioDevice> somium_list_output_devices()
{
    return somium::JackOutput::availableDevices();
}
