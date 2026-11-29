#include "platform/midiinput.h"

#include <QTimer>

#ifdef Q_OS_WIN
#include <atomic>
#include <qt_windows.h>
#include <mmsystem.h>
#elif defined(Q_OS_LINUX)
#include <alsa/asoundlib.h>
#endif

namespace somium {

struct MidiInput::State
{
#ifdef Q_OS_WIN
    HMIDIIN input = nullptr;
    std::atomic<int> lastNote{-1};

    static void CALLBACK receive(HMIDIIN, UINT event, DWORD_PTR opaque, DWORD_PTR data, DWORD_PTR)
    {
        if ((event == MIM_DATA || event == MIM_MOREDATA) && (data & 0xf0) == 0x90 && (data & 0x7f0000) != 0)
            reinterpret_cast<State *>(opaque)->lastNote.store((data >> 8) & 0x7f, std::memory_order_relaxed);
    }

    ~State()
    {
        if (input) {
            midiInStop(input);
            midiInReset(input);
            midiInClose(input);
        }
    }
#elif defined(Q_OS_LINUX)
    snd_seq_t *input = nullptr;
    int sourceClient = -1;
    int sourcePort = -1;

    ~State()
    {
        if (input)
            snd_seq_close(input);
    }
#endif
};

MidiInput::MidiInput(QObject *parent)
    : QObject(parent), timer_(new QTimer(this))
{
    timer_->setTimerType(Qt::PreciseTimer);
    timer_->setInterval(4);
    connect(timer_, &QTimer::timeout, this, &MidiInput::poll);
}

MidiInput::~MidiInput() = default;

QList<MidiPort> MidiInput::ports(QString &error) const
{
    QList<MidiPort> result;
#ifdef Q_OS_WIN
    Q_UNUSED(error);
    for (UINT index = 0; index < midiInGetNumDevs(); ++index) {
        MIDIINCAPSW info{};
        if (midiInGetDevCapsW(index, &info, sizeof(info)) == MMSYSERR_NOERROR)
            result.append({QString::fromWCharArray(info.szPname), int(index)});
    }
#elif defined(Q_OS_LINUX)
    State discovery;
    const int status = snd_seq_open(&discovery.input, "default", SND_SEQ_OPEN_INPUT, SND_SEQ_NONBLOCK);
    if (status < 0) {
        error = tr("ALSA MIDI input is unavailable. %1").arg(QString::fromLocal8Bit(snd_strerror(status)));
        return result;
    }
    snd_seq_client_info_t *client;
    snd_seq_port_info_t *port;
    snd_seq_client_info_alloca(&client);
    snd_seq_port_info_alloca(&port);
    snd_seq_client_info_set_client(client, -1);
    while (snd_seq_query_next_client(discovery.input, client) >= 0) {
        const auto clientId = snd_seq_client_info_get_client(client);
        if (clientId == 0 || clientId == snd_seq_client_id(discovery.input)
            || (state_ && clientId == snd_seq_client_id(state_->input)))
            continue;
        snd_seq_port_info_set_client(port, clientId);
        snd_seq_port_info_set_port(port, -1);
        while (snd_seq_query_next_port(discovery.input, port) >= 0) {
            constexpr unsigned required = SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ;
            if ((snd_seq_port_info_get_capability(port) & required) != required)
                continue;
            const auto portId = snd_seq_port_info_get_port(port);
            const auto name = QString::fromLocal8Bit(snd_seq_port_info_get_name(port));
            result.append({tr("%1 · %2 (%3:%4)").arg(QString::fromLocal8Bit(snd_seq_client_info_get_name(client)), name)
                .arg(clientId).arg(portId), (clientId << 8) | portId});
        }
    }
#else
    error = tr("MIDI input is unavailable on this platform.");
#endif
    return result;
}

bool MidiInput::open(int id, QString &error)
{
    close();
    auto state = std::make_unique<State>();
#ifdef Q_OS_WIN
    auto status = midiInOpen(&state->input, id, reinterpret_cast<DWORD_PTR>(&State::receive),
                             reinterpret_cast<DWORD_PTR>(state.get()), CALLBACK_FUNCTION | MIDI_IO_STATUS);
    if (status == MMSYSERR_NOERROR)
        status = midiInStart(state->input);
    if (status != MMSYSERR_NOERROR) {
        wchar_t message[MAXERRORLENGTH]{};
        midiInGetErrorTextW(status, message, MAXERRORLENGTH);
        error = tr("Could not open MIDI input. %1").arg(QString::fromWCharArray(message));
        return false;
    }
#elif defined(Q_OS_LINUX)
    state->sourceClient = id >> 8;
    state->sourcePort = id & 0xff;
    int status = snd_seq_open(&state->input, "default", SND_SEQ_OPEN_DUPLEX, SND_SEQ_NONBLOCK);
    if (status >= 0) {
        snd_seq_set_client_name(state->input, "Somium");
        const auto port = snd_seq_create_simple_port(state->input, "Trigger Input",
            SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE, SND_SEQ_PORT_TYPE_APPLICATION | SND_SEQ_PORT_TYPE_MIDI_GENERIC);
        status = port < 0 ? port : snd_seq_connect_from(state->input, port, state->sourceClient, state->sourcePort);
        if (status >= 0)
            snd_seq_connect_from(state->input, port, SND_SEQ_CLIENT_SYSTEM, SND_SEQ_PORT_SYSTEM_ANNOUNCE);
    }
    if (status < 0) {
        error = tr("Could not open MIDI input. %1").arg(QString::fromLocal8Bit(snd_strerror(status)));
        return false;
    }
#else
    Q_UNUSED(id);
    error = tr("MIDI input is unavailable on this platform.");
    return false;
#endif
    state_ = std::move(state);
    timer_->start();
    return true;
}

void MidiInput::close()
{
    timer_->stop();
    state_.reset();
}

void MidiInput::poll()
{
    if (!state_)
        return;
    int note = -1;
#ifdef Q_OS_WIN
    note = state_->lastNote.exchange(-1, std::memory_order_relaxed);
#elif defined(Q_OS_LINUX)
    for (int eventCount = 0; eventCount < 64; ++eventCount) {
        snd_seq_event_t *event = nullptr;
        const int status = snd_seq_event_input(state_->input, &event);
        if (status == -EAGAIN || status == -ENOSPC)
            break;
        if (status < 0) {
            close();
            emit disconnected(tr("The MIDI input disconnected. %1").arg(QString::fromLocal8Bit(snd_strerror(status))));
            return;
        }
        if (event && (event->type == SND_SEQ_EVENT_PORT_EXIT || event->type == SND_SEQ_EVENT_CLIENT_EXIT)
            && event->data.addr.client == state_->sourceClient
            && (event->type == SND_SEQ_EVENT_CLIENT_EXIT || event->data.addr.port == state_->sourcePort)) {
            close();
            emit disconnected(tr("The selected MIDI input disconnected."));
            return;
        }
        if (event && event->type == SND_SEQ_EVENT_NOTEON && event->data.note.velocity > 0)
            note = event->data.note.note;
    }
#endif
    if (note >= 0)
        emit noteOn(note);
}

} // namespace somium
