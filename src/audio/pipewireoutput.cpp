#include "audio/output.h"

#include <QCoreApplication>
#include <QTimer>

#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <map>
#include <utility>
#include <vector>

namespace somium {
namespace {

struct Speaker {
    const char *name;
    spa_audio_channel position;
};

constexpr std::array waveSpeakers{
    Speaker{"FL", SPA_AUDIO_CHANNEL_FL}, Speaker{"FR", SPA_AUDIO_CHANNEL_FR},
    Speaker{"FC", SPA_AUDIO_CHANNEL_FC}, Speaker{"LFE", SPA_AUDIO_CHANNEL_LFE},
    Speaker{"RL", SPA_AUDIO_CHANNEL_RL}, Speaker{"RR", SPA_AUDIO_CHANNEL_RR},
    Speaker{"FLC", SPA_AUDIO_CHANNEL_FLC}, Speaker{"FRC", SPA_AUDIO_CHANNEL_FRC},
    Speaker{"RC", SPA_AUDIO_CHANNEL_RC}, Speaker{"SL", SPA_AUDIO_CHANNEL_SL},
    Speaker{"SR", SPA_AUDIO_CHANNEL_SR}, Speaker{"TC", SPA_AUDIO_CHANNEL_TC},
    Speaker{"TFL", SPA_AUDIO_CHANNEL_TFL}, Speaker{"TFC", SPA_AUDIO_CHANNEL_TFC},
    Speaker{"TFR", SPA_AUDIO_CHANNEL_TFR}, Speaker{"TRL", SPA_AUDIO_CHANNEL_TRL},
    Speaker{"TRC", SPA_AUDIO_CHANNEL_TRC}, Speaker{"TRR", SPA_AUDIO_CHANNEL_TRR}
};

class LoopLock
{
public:
    explicit LoopLock(pw_thread_loop *loop) : loop_(loop) { pw_thread_loop_lock(loop_); }
    ~LoopLock() { pw_thread_loop_unlock(loop_); }
    LoopLock(const LoopLock &) = delete;
    LoopLock &operator=(const LoopLock &) = delete;

private:
    pw_thread_loop *loop_;
};

class PipeWireOutput final : public AudioOutput
{
public:
    PipeWireOutput()
    {
        routeTimer_.setSingleShot(true);
        routeTimer_.setInterval(120);
        QObject::connect(&routeTimer_, &QTimer::timeout, &routeTimer_, [this] {
            if (!stream_)
                return;
            bool reopen;
            {
                const LoopLock lock(loop_);
                const auto current = destination();
                reopen = streamFailed() || current == PW_ID_ANY
                    || hasMatchingLayout(current) != openedLayoutMatches_;
                if (!reopen && current == openedDestination_)
                    return;
                if (!reopen)
                    setDestination(current);
                else if (current != PW_ID_ANY)
                    nextTarget_ = nodes_.at(current).name;
            }
            if (routeChanged_)
                routeChanged_(reopen);
        });
    }

    ~PipeWireOutput() override { disconnect(); }

    void setDevice(const QString &device) override { device_ = device; }

    // Sinks are named by the graph, so the choice is the node name and survives
    // restarts of the server. Listing needs the registry, not a stream: connect,
    // wait for the initial globals, and read the sink nodes.
    static QList<AudioDevice> availableDevices()
    {
        QList<AudioDevice> devices;
        PipeWireOutput output;
        if (!output.connectServer())
            return devices;
        {
            const LoopLock lock(output.loop_);
            output.waitForSync();
            for (const auto &[id, node] : output.nodes_) {
                Q_UNUSED(id);
                if (node.mediaClass == "Audio/Sink")
                    devices.append({QString::fromUtf8(node.name), node.label});
            }
        }
        devices.prepend({QString{}, text("Default sink")});
        return devices;
    }

    int start(int sourceRate, int sourceChannels, quint32 directSpeakerMask, QString &error) override
    {
        const auto target = nextTarget_.isEmpty() ? device_.toUtf8() : std::exchange(nextTarget_, {});
        reset();
        if (sourceChannels > 2 && (directSpeakerMask >> waveSpeakers.size()) == 0
            && std::popcount(directSpeakerMask) == sourceChannels)
            preferredSpeakerMask_ = directSpeakerMask;
        if (!connectServer()) {
            error = text("Could not connect to PipeWire.");
            return 0;
        }

        const LoopLock lock(loop_);
        if (preferredSpeakerMask_) {
            if (openStream(sourceRate, sourceChannels, preferredSpeakerMask_, target) && openedLayoutMatches_)
                return rate_;
            closeStream();
        }
        if (openStream(sourceRate, qMin(sourceChannels, 2), 0, target))
            return rate_;

        error = streamError_.isEmpty() ? text("PipeWire could not open a playback route.")
                                      : text("PipeWire could not open a playback route. %1").arg(streamError_);
        closeStream();
        return 0;
    }

    QString backendName() const override { return QStringLiteral("PipeWire"); }
    QString deviceName() const override { return destinationName_; }
    int channels() const override { return channels_; }

    qint64 framesFree() const override
    {
        const LoopLock lock(loop_);
        const auto limit = std::min(bufferFrames_, std::max({qint64{2 * outputBlockFrames},
                                                            rate_ / qint64{32}, requested_ + rate_ / 100}));
        return qMax<qint64>(0, limit - pending_);
    }

    qint64 queuedFrames() const override
    {
        const LoopLock lock(loop_);
        return queuedFramesLocked();
    }

    qint64 write(const float *samples, qint64 frames) override
    {
        const LoopLock lock(loop_);
        if (frames < 0 || frames > outputBlockFrames || streamFailed())
            return -1;
        const auto accepted = qMin(frames, bufferFrames_ - pending_);
        const auto tail = (head_ + pending_) % bufferFrames_;
        const auto contiguous = qMin(accepted, bufferFrames_ - tail);
        std::copy_n(samples, contiguous * channels_, buffer_.data() + tail * channels_);
        std::copy_n(samples + contiguous * channels_, (accepted - contiguous) * channels_, buffer_.data());
        pending_ += accepted;
        submitted_ += accepted;
        return accepted;
    }

    bool failed() const override
    {
        const LoopLock lock(loop_);
        return streamFailed();
    }

    void finish() override
    {
        const LoopLock lock(loop_);
        if (pending_ != 0 || draining_ || drainComplete_)
            return;
        if (submitted_ == 0) {
            drainComplete_ = true;
            return;
        }
        if (pw_stream_flush(stream_, true) < 0)
            failed_ = true;
        else
            draining_ = true;
    }

    bool drained() const override
    {
        const LoopLock lock(loop_);
        return drainComplete_;
    }

    void pause(bool paused) override
    {
        const LoopLock lock(loop_);
        if (paused == paused_)
            return;
        if (paused)
            pausedQueue_ = queuedFramesLocked();
        if (pw_stream_set_active(stream_, !paused) < 0)
            failed_ = true;
        paused_ = paused;
    }

    void reset() override
    {
        if (loop_) {
            const LoopLock lock(loop_);
            closeStream();
        }
        routeTimer_.stop();
        nextTarget_.clear();
        preferredSpeakerMask_ = 0;
    }

    void onRouteChanged(std::function<void(bool reopen)> handler) override { routeChanged_ = std::move(handler); }

private:
    struct Node {
        QByteArray name;
        QByteArray mediaClass;
        QString label;
    };

    struct Port {
        uint32_t node;
        quint32 speaker;
    };

    struct Link {
        uint32_t output;
        uint32_t input;
    };

    static QString text(const char *message) { return QCoreApplication::translate("AudioOutput", message); }

    static bool is(const char *value, const char *expected) { return value && std::strcmp(value, expected) == 0; }

    static uint32_t objectId(const spa_dict *properties, const char *key)
    {
        bool ok = false;
        const auto id = QByteArray(spa_dict_lookup(properties, key)).toUInt(&ok);
        return ok ? id : PW_ID_ANY;
    }

    void notifyRouteChanged()
    {
        QMetaObject::invokeMethod(&routeTimer_, [this] { routeTimer_.start(); }, Qt::QueuedConnection);
    }

    bool connectServer()
    {
        if (loop_) {
            {
                const LoopLock lock(loop_);
                if (!serverFailed_)
                    return true;
            }
            disconnect();
        }
        static const bool initialized = [] {
            pw_init(nullptr, nullptr);
            return true;
        }();
        Q_UNUSED(initialized);
        loop_ = pw_thread_loop_new("somium-pipewire", nullptr);
        if (!loop_)
            return false;
        context_ = pw_context_new(pw_thread_loop_get_loop(loop_), nullptr, 0);
        if (context_)
            core_ = pw_context_connect(context_, nullptr, 0);
        if (core_) {
            pw_core_add_listener(core_, &coreListener_, &coreEvents_, this);
            registry_ = pw_core_get_registry(core_, PW_VERSION_REGISTRY, 0);
        }
        if (!registry_) {
            disconnect();
            return false;
        }
        pw_registry_add_listener(registry_, &registryListener_, &registryEvents_, this);
        if (pw_thread_loop_start(loop_) < 0) {
            disconnect();
            return false;
        }
        return true;
    }

    // Waits until the server has answered a core sync, which means every global
    // before it has been delivered to the registry listener. The caller holds
    // the loop lock.
    void waitForSync()
    {
        if (!core_)
            return;
        syncAnswered_ = false;
        pw_core_sync(core_, PW_ID_CORE, 0);
        timespec deadline{};
        if (pw_thread_loop_get_time(loop_, &deadline, 2000 * SPA_NSEC_PER_MSEC) < 0)
            return;
        while (!syncAnswered_ && !serverFailed_) {
            if (pw_thread_loop_timed_wait_full(loop_, &deadline) < 0)
                return;
        }
    }

    void disconnect()
    {
        if (!loop_)
            return;
        pw_thread_loop_stop(loop_);
        closeStream();
        if (registry_) {
            pw_proxy_destroy(reinterpret_cast<pw_proxy *>(registry_));
            registry_ = nullptr;
        }
        if (core_) {
            pw_core_disconnect(core_);
            core_ = nullptr;
        }
        if (context_) {
            pw_context_destroy(context_);
            context_ = nullptr;
        }
        pw_thread_loop_destroy(loop_);
        loop_ = nullptr;
        serverFailed_ = false;
        nodes_.clear();
        ports_.clear();
        links_.clear();
    }

    bool openStream(int rate, int channels, quint32 speakerMask, const QByteArray &target)
    {
        channels_ = channels;
        rate_ = rate;
        bufferFrames_ = qMax(8192, rate / 20);
        buffer_.resize(bufferFrames_ * channels);
        const auto latency = QByteArray::number(qMax(1, rate / 100)) + '/' + QByteArray::number(rate);
        auto *properties = pw_properties_new(PW_KEY_APP_NAME, "Somium", PW_KEY_MEDIA_TYPE, "Audio",
                                             PW_KEY_MEDIA_CATEGORY, "Playback", PW_KEY_MEDIA_ROLE, "Music",
                                             PW_KEY_NODE_LATENCY, latency.constData(),
                                             PW_KEY_STREAM_DONT_REMIX, speakerMask ? "true" : "false", nullptr);
        if (properties && !target.isEmpty())
            pw_properties_set(properties, PW_KEY_TARGET_OBJECT, target.constData());
        stream_ = pw_stream_new(core_, "Somium Playback", properties);
        if (!stream_)
            return false;
        pw_stream_add_listener(stream_, &streamListener_, &streamEvents_, this);

        spa_audio_info_raw format{};
        format.format = SPA_AUDIO_FORMAT_F32;
        format.rate = rate;
        format.channels = channels;
        if (speakerMask) {
            auto *position = format.position;
            for (size_t index = 0; index < waveSpeakers.size(); ++index) {
                if (speakerMask & (quint32{1} << index))
                    *position++ = waveSpeakers[index].position;
            }
        } else if (channels == 1) {
            format.position[0] = SPA_AUDIO_CHANNEL_MONO;
        } else {
            format.position[0] = SPA_AUDIO_CHANNEL_FL;
            format.position[1] = SPA_AUDIO_CHANNEL_FR;
        }
        std::array<uint32_t, 256> storage;
        auto builder = SPA_POD_BUILDER_INIT(storage.data(), sizeof(storage));
        const spa_pod *parameters[] = {spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &format)};
        const auto flags = static_cast<pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS);
        if (pw_stream_connect(stream_, PW_DIRECTION_OUTPUT, PW_ID_ANY, flags, parameters, 1) < 0)
            return false;

        timespec deadline{};
        if (pw_thread_loop_get_time(loop_, &deadline, 1200 * SPA_NSEC_PER_MSEC) < 0)
            return false;
        while (!serverFailed_ && !failed_) {
            if (state_ == PW_STREAM_STATE_STREAMING && formatReady_) {
                const auto node = destination();
                if (node != PW_ID_ANY) {
                    // The server drops an unknown target and connects the
                    // default instead, which would play to an interface the
                    // reader did not choose.
                    if (!target.isEmpty() && nodes_.at(node).name != target) {
                        streamError_ = text("The selected sink is unavailable. Choose another output device in Playback preferences.");
                        return false;
                    }
                    setDestination(node);
                    return true;
                }
            }
            if (pw_thread_loop_timed_wait_full(loop_, &deadline) < 0)
                break;
        }
        return false;
    }

    void closeStream()
    {
        if (stream_) {
            pw_stream_destroy(stream_);
            stream_ = nullptr;
        }
        state_ = PW_STREAM_STATE_UNCONNECTED;
        openedDestination_ = PW_ID_ANY;
        channels_ = rate_ = 0;
        head_ = pending_ = requested_ = submitted_ = pausedQueue_ = graphQueued_ = 0;
        openedLayoutMatches_ = formatReady_ = failed_ = paused_ = draining_ = drainComplete_ = false;
        streamError_.clear();
        destinationName_.clear();
    }

    uint32_t destination() const
    {
        const auto node = pw_stream_get_node_id(stream_);
        for (const auto &[id, link] : links_) {
            if (link.output == node && nodes_.contains(link.input))
                return link.input;
        }
        return PW_ID_ANY;
    }

    void setDestination(uint32_t node)
    {
        openedDestination_ = node;
        destinationName_ = nodes_.at(node).label;
        openedLayoutMatches_ = hasMatchingLayout(node);
    }

    bool hasMatchingLayout(uint32_t node) const
    {
        if (!preferredSpeakerMask_)
            return false;
        quint32 mask = 0;
        int count = 0;
        for (const auto &[id, port] : ports_) {
            if (port.node == node) {
                mask |= port.speaker;
                ++count;
            }
        }
        return mask == preferredSpeakerMask_ && count == std::popcount(preferredSpeakerMask_);
    }

    bool streamFailed() const { return failed_ || serverFailed_ || state_ == PW_STREAM_STATE_UNCONNECTED; }

    qint64 queuedFramesLocked() const
    {
        if (drainComplete_)
            return 0;
        if (paused_)
            return pausedQueue_;
        pw_time time{};
        const auto now = std::chrono::steady_clock::now().time_since_epoch();
        if (pw_stream_get_time_n(stream_, &time, sizeof(time)) == 0 && time.rate.denom && time.rate.num) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(now).count() - time.now;
            const auto delay = double(time.delay) * time.rate.num / time.rate.denom - double(elapsed) / SPA_NSEC_PER_SEC;
            graphQueued_ = static_cast<qint64>(time.queued + time.buffered)
                + static_cast<qint64>(qMax(0.0, delay) * rate_);
        }
        return qMin(submitted_, pending_ + graphQueued_);
    }

    void process()
    {
        auto *buffer = pw_stream_dequeue_buffer(stream_);
        if (!buffer)
            return;
        const auto stride = channels_ * sizeof(float);
        auto &data = buffer->buffer->datas[0];
        auto *samples = static_cast<float *>(data.data);
        const auto limit = data.maxsize / stride;
        requested_ = qMin<uint64_t>(buffer->requested ? buffer->requested : limit, limit);
        const auto frames = samples ? qMin(requested_, pending_) : 0;
        if (frames > 0) {
            const auto contiguous = qMin(frames, bufferFrames_ - head_);
            std::copy_n(buffer_.data() + head_ * channels_, contiguous * channels_, samples);
            std::copy_n(buffer_.data(), (frames - contiguous) * channels_, samples + contiguous * channels_);
            head_ = (head_ + frames) % bufferFrames_;
            pending_ -= frames;
        }
        data.chunk->offset = 0;
        data.chunk->stride = stride;
        data.chunk->size = frames * stride;
        buffer->size = frames;
        if (pw_stream_queue_buffer(stream_, buffer) < 0)
            failed_ = true;
    }

    void addGlobal(uint32_t id, const char *type, const spa_dict *properties)
    {
        if (!properties)
            return;
        if (is(type, PW_TYPE_INTERFACE_Node)) {
            const char *label = spa_dict_lookup(properties, PW_KEY_NODE_DESCRIPTION);
            const char *name = spa_dict_lookup(properties, PW_KEY_NODE_NAME);
            const char *mediaClass = spa_dict_lookup(properties, PW_KEY_MEDIA_CLASS);
            nodes_.emplace(id, Node{QByteArray(name), QByteArray(mediaClass),
                                    QString::fromUtf8(label ? label : name)});
        } else if (is(type, PW_TYPE_INTERFACE_Port)
                   && is(spa_dict_lookup(properties, PW_KEY_PORT_DIRECTION), "in")) {
            const auto *channel = spa_dict_lookup(properties, PW_KEY_AUDIO_CHANNEL);
            if (!channel)
                return;
            const auto speaker = std::find_if(waveSpeakers.begin(), waveSpeakers.end(),
                [channel](const Speaker &speaker) { return is(channel, speaker.name); });
            const auto node = objectId(properties, PW_KEY_NODE_ID);
            ports_.emplace(id, Port{node, speaker == waveSpeakers.end() ? 0u
                : quint32{1} << std::distance(waveSpeakers.begin(), speaker)});
            if (node == openedDestination_)
                notifyRouteChanged();
        } else if (is(type, PW_TYPE_INTERFACE_Link)) {
            const auto output = objectId(properties, PW_KEY_LINK_OUTPUT_NODE);
            links_.emplace(id, Link{output, objectId(properties, PW_KEY_LINK_INPUT_NODE)});
            if (stream_ && output == pw_stream_get_node_id(stream_))
                notifyRouteChanged();
        }
        pw_thread_loop_signal(loop_, false);
    }

    void removeGlobal(uint32_t id)
    {
        const auto port = ports_.extract(id);
        const auto link = links_.extract(id);
        nodes_.erase(id);
        if (stream_ && (id == openedDestination_ || (!port.empty() && port.mapped().node == openedDestination_)
                        || (!link.empty() && link.mapped().output == pw_stream_get_node_id(stream_))))
            notifyRouteChanged();
    }

    static const pw_core_events coreEvents_;
    static const pw_registry_events registryEvents_;
    static const pw_stream_events streamEvents_;

    QTimer routeTimer_;
    std::function<void(bool reopen)> routeChanged_;
    pw_thread_loop *loop_ = nullptr;
    pw_context *context_ = nullptr;
    pw_core *core_ = nullptr;
    pw_registry *registry_ = nullptr;
    pw_stream *stream_ = nullptr;
    spa_hook coreListener_{};
    spa_hook registryListener_{};
    spa_hook streamListener_{};
    pw_stream_state state_ = PW_STREAM_STATE_UNCONNECTED;
    std::map<uint32_t, Node> nodes_;
    std::map<uint32_t, Port> ports_;
    std::map<uint32_t, Link> links_;
    uint32_t openedDestination_ = PW_ID_ANY;
    QByteArray nextTarget_;
    QString device_;
    QString destinationName_;
    QString streamError_;
    std::vector<float> buffer_;
    int rate_ = 0;
    int channels_ = 0;
    quint32 preferredSpeakerMask_ = 0;
    qint64 bufferFrames_ = 0;
    qint64 head_ = 0;
    qint64 pending_ = 0;
    qint64 requested_ = 0;
    qint64 submitted_ = 0;
    qint64 pausedQueue_ = 0;
    mutable qint64 graphQueued_ = 0;
    bool openedLayoutMatches_ = false;
    bool formatReady_ = false;
    bool syncAnswered_ = false;
    bool failed_ = false;
    bool serverFailed_ = false;
    bool paused_ = false;
    bool draining_ = false;
    bool drainComplete_ = false;
};

const pw_core_events PipeWireOutput::coreEvents_{
    .version = PW_VERSION_CORE_EVENTS,
    .done = [](void *data, uint32_t id, int) {
        auto &output = *static_cast<PipeWireOutput *>(data);
        if (id != PW_ID_CORE)
            return;
        output.syncAnswered_ = true;
        pw_thread_loop_signal(output.loop_, false);
    },
    .error = [](void *data, uint32_t id, int, int result, const char *) {
        auto &output = *static_cast<PipeWireOutput *>(data);
        if (id == PW_ID_CORE && result == -EPIPE) {
            output.serverFailed_ = true;
            pw_thread_loop_signal(output.loop_, false);
            output.notifyRouteChanged();
        }
    }
};

const pw_registry_events PipeWireOutput::registryEvents_{
    .version = PW_VERSION_REGISTRY_EVENTS,
    .global = [](void *data, uint32_t id, uint32_t, const char *type, uint32_t, const spa_dict *properties) {
        static_cast<PipeWireOutput *>(data)->addGlobal(id, type, properties);
    },
    .global_remove = [](void *data, uint32_t id) { static_cast<PipeWireOutput *>(data)->removeGlobal(id); }
};

const pw_stream_events PipeWireOutput::streamEvents_{
    .version = PW_VERSION_STREAM_EVENTS,
    .state_changed = [](void *data, pw_stream_state, pw_stream_state state, const char *error) {
        auto &output = *static_cast<PipeWireOutput *>(data);
        output.state_ = state;
        if (state == PW_STREAM_STATE_ERROR) {
            output.failed_ = true;
            output.streamError_ = QString::fromUtf8(error);
            output.notifyRouteChanged();
        }
        pw_thread_loop_signal(output.loop_, false);
    },
    .param_changed = [](void *data, uint32_t id, const spa_pod *param) {
        if (id != SPA_PARAM_Format)
            return;
        auto &output = *static_cast<PipeWireOutput *>(data);
        spa_audio_info_raw format{};
        output.formatReady_ = param && spa_format_audio_raw_parse(param, &format) >= 0
            && format.format == SPA_AUDIO_FORMAT_F32 && format.rate == unsigned(output.rate_)
            && format.channels == unsigned(output.channels_);
        if (param && !output.formatReady_)
            output.failed_ = true;
        pw_thread_loop_signal(output.loop_, false);
    },
    .process = [](void *data) { static_cast<PipeWireOutput *>(data)->process(); },
    .drained = [](void *data) { static_cast<PipeWireOutput *>(data)->drainComplete_ = true; }
};

} // namespace
} // namespace somium

extern "C" Q_DECL_EXPORT somium::AudioOutput *somium_create_output()
{
    return new somium::PipeWireOutput;
}

extern "C" Q_DECL_EXPORT QList<somium::AudioDevice> somium_list_output_devices()
{
    return somium::PipeWireOutput::availableDevices();
}
