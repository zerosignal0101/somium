#include "audio/decoder.h"
#include "audio/midifile.h"

#include <QCoreApplication>

#include <fluidsynth.h>

#include <algorithm>
#include <vector>

namespace somium {
namespace {

struct MidiDecoderText {
    Q_DECLARE_TR_FUNCTIONS(MidiDecoder)
};

class MidiDecoder final : public AudioDecoder
{
public:
    explicit MidiDecoder(MidiFile file) : file_(std::move(file)) {}

    bool open(const QString &soundFont)
    {
        settings_.reset(new_fluid_settings());
        if (!settings_)
            return false;
        fluid_settings_setnum(settings_.get(), "synth.sample-rate", midiRenderRate);
        fluid_settings_setnum(settings_.get(), "synth.gain", 0.5);
        fluid_settings_setint(settings_.get(), "synth.reverb.active", 0);
        fluid_settings_setint(settings_.get(), "synth.chorus.active", 0);
        fluid_settings_setstr(settings_.get(), "synth.midi-bank-select", "mma");
        synth_.reset(new_fluid_synth(settings_.get()));
        if (!synth_ || fluid_synth_sfload(synth_.get(), soundFont.toUtf8().constData(), true) == FLUID_FAILED)
            return false;
        blockFrames_ = fluid_synth_get_internal_bufsize(synth_.get());
        if (blockFrames_ <= 0)
            return false;
        samples_.resize(blockFrames_ * 2);
        return true;
    }

    AudioStream stream() const override
    {
        return {file_.frames, midiRenderRate, 2, 32, 3};
    }

    int read(qint64 firstFrame, std::span<float> interleaved) override
    {
        if (firstFrame < 0 || firstFrame >= file_.frames)
            return 0;
        const auto frames = std::min({file_.frames - firstFrame, qint64(interleaved.size() / 2), qint64(8192)});
        qint64 written = 0;
        while (written < frames) {
            const auto position = firstFrame + written;
            const auto block = position / blockFrames_ * blockFrames_;
            if (block != bufferedFrame_ && !renderBlock(block))
                return -1;
            const auto offset = position - block;
            const auto available = qMin(frames - written, blockFrames_ - offset);
            std::copy_n(samples_.data() + 2 * offset, 2 * available, interleaved.data() + 2 * written);
            written += available;
        }
        return static_cast<int>(written);
    }

private:
    bool renderBlock(qint64 block)
    {
        if (block < nextFrame_) {
            fluid_synth_system_reset(synth_.get());
            nextFrame_ = 0;
            nextEvent_ = 0;
        }
        while (nextFrame_ <= block) {
            while (nextEvent_ < file_.events.size() && file_.events.at(nextEvent_).frame <= nextFrame_)
                dispatch(file_.events.at(nextEvent_++));
            if (nextFrame_ < block && fluid_synth_get_active_voice_count(synth_.get()) == 0) {
                const auto eventFrame = nextEvent_ < file_.events.size() ? file_.events.at(nextEvent_).frame : block;
                nextFrame_ = qMin(block, (eventFrame + blockFrames_ - 1) / blockFrames_ * blockFrames_);
                continue;
            }
            const auto result = fluid_synth_write_float(synth_.get(), blockFrames_, samples_.data(), 0, 2,
                                                        samples_.data(), 1, 2);
            if (result != FLUID_OK)
                return false;
            nextFrame_ += blockFrames_;
        }
        bufferedFrame_ = block;
        return true;
    }

    void dispatch(const MidiEvent &event)
    {
        auto *synth = synth_.get();
        switch (event.kind) {
        case MidiEventKind::Reset:
            fluid_synth_system_reset(synth);
            return;
        case MidiEventKind::Release:
            for (int channel = 0; channel < 16; ++channel) {
                fluid_synth_cc(synth, channel, 64, 0);
                fluid_synth_cc(synth, channel, 66, 0);
                fluid_synth_all_notes_off(synth, channel);
            }
            return;
        case MidiEventKind::SystemExclusive:
            fluid_synth_sysex(synth, event.systemExclusive.constData(), static_cast<int>(event.systemExclusive.size()),
                              nullptr, nullptr, nullptr, false);
            return;
        case MidiEventKind::Channel:
            break;
        }
        const auto channel = event.status & 15;
        switch (event.status & 0xf0) {
        case 0x80: fluid_synth_noteoff(synth, channel, event.first); break;
        case 0x90: fluid_synth_noteon(synth, channel, event.first, event.second); break;
        case 0xa0: fluid_synth_key_pressure(synth, channel, event.first, event.second); break;
        case 0xb0: fluid_synth_cc(synth, channel, event.first, event.second); break;
        case 0xc0: fluid_synth_program_change(synth, channel, event.first); break;
        case 0xd0: fluid_synth_channel_pressure(synth, channel, event.first); break;
        case 0xe0: fluid_synth_pitch_bend(synth, channel, event.first | (event.second << 7)); break;
        }
    }

    MidiFile file_;
    std::unique_ptr<fluid_settings_t, decltype(&delete_fluid_settings)> settings_{nullptr, delete_fluid_settings};
    std::unique_ptr<fluid_synth_t, decltype(&delete_fluid_synth)> synth_{nullptr, delete_fluid_synth};
    std::vector<float> samples_;
    int blockFrames_ = 0;
    qsizetype nextEvent_ = 0;
    qint64 bufferedFrame_ = -1;
    qint64 nextFrame_ = 0;
};

} // namespace
} // namespace somium

extern "C" Q_DECL_EXPORT somium::AudioDecoder *somium_open_midi(const QString &path, const QString &soundFont, QString &error)
{
    using namespace somium;
    auto file = readMidiFile(path, TagEncoding::Automatic, {}, true);
    if (file.tracks.isEmpty()) {
        error = MidiDecoderText::tr("This file is not a supported Standard MIDI File.");
        return nullptr;
    }
    auto decoder = std::make_unique<MidiDecoder>(std::move(file));
    if (!decoder->open(soundFont)) {
        error = MidiDecoderText::tr("Could not load the SoundFont %1. Choose a readable .sf2 on the "
                                    "Playback tab in Preferences.").arg(soundFont);
        return nullptr;
    }
    return decoder.release();
}
