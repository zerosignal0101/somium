#include "audio/clip.h"
#include "audio/decoder.h"
#include "audio/devices.h"
#include "audio/midifile.h"
#include "audio/peaks.h"
#include "audio/playback.h"
#include "audio/recording.h"
#include "audio/spectrum.h"
#include "metadata/filemetadata.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QFuture>
#include <QProcess>
#include <QSet>
#include <QTemporaryDir>
#include <QTimer>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <future>
#include <numbers>
#include <tuple>
#include <vector>

namespace {

template <class Integer>
QByteArray littleEndian(Integer value)
{
    QByteArray bytes(sizeof(value), Qt::Uninitialized);
    qToLittleEndian(value, bytes.data());
    return bytes;
}

template <class Integer>
QByteArray bigEndian(Integer value)
{
    QByteArray bytes(sizeof(value), Qt::Uninitialized);
    qToBigEndian(value, bytes.data());
    return bytes;
}

QByteArray chunk(const QByteArray &name, const QByteArray &payload)
{
    return name + littleEndian(static_cast<quint32>(payload.size())) + payload
        + QByteArray(payload.size() % 2, '\0');
}

QByteArray digest(const QString &name)
{
    QFile file(name);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    return file.open(QIODevice::ReadOnly) && hash.addData(&file) ? hash.result() : QByteArray{};
}

bool waveFile(const QString &path, int encoding, int bits, QByteArray payload, QByteArray metadata = {}, int channels = 2,
              quint32 speakerMask = 0)
{
    const auto blockAlign = static_cast<quint16>(channels * bits / 8);
    auto format = littleEndian(static_cast<quint16>(speakerMask ? 0xfffe : encoding)) + littleEndian(quint16(channels))
        + littleEndian(quint32{48000}) + littleEndian(quint32{48000} * blockAlign)
        + littleEndian(blockAlign) + littleEndian(static_cast<quint16>(bits));
    if (speakerMask)
        format += littleEndian(quint16{22}) + littleEndian(quint16(bits)) + littleEndian(speakerMask)
            + littleEndian(quint32(encoding)) + QByteArray::fromHex("00001000800000aa00389b71");
    const auto body = QByteArrayLiteral("WAVE") + chunk(QByteArrayLiteral("fmt "), format)
        + chunk(QByteArrayLiteral("data"), payload) + metadata;
    const auto wave = QByteArrayLiteral("RIFF") + littleEndian(static_cast<quint32>(body.size())) + body;
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(wave) == wave.size();
}

somium::ClipExport exportClips(const QString &source, const QDir &root, const QString &name,
                              const QList<somium::FrameRange> &ranges, somium::ClipPreset preset,
                              somium::PitchSpeedSettings pitchSpeed = {})
{
    QPromise<somium::ClipExport> promise;
    const auto future = promise.future();
    promise.start();
    somium::exportWaveClips(promise, source, root.absolutePath(), QStringList(ranges.size(), name), ranges, preset,
                           somium::TagEncoding::Automatic, {}, pitchSpeed);
    promise.finish();
    return future.result();
}

bool exerciseDecoder(const QDir &root)
{
    QString error;
    const auto path = root.filePath(QStringLiteral("int24.wav"));
    const auto raw = QByteArray::fromHex("000080000040ffff7f0000c0");
    if (!waveFile(path, 1, 24, raw))
        return false;
    const auto decoder = somium::openAudio(path, error);
    if (!decoder)
        return false;
    const auto stream = decoder->stream();
    std::array<float, 4> samples;
    if (stream.bits != 24 || stream.channels != 2 || stream.rate != 48000 || stream.frames != 2
        || decoder->read(0, samples) != 2 || samples[0] != -1 || samples[1] != 0.5f
        || std::abs(samples[2] - (1.0f - 1.0f / 8388608)) > 1e-7f || samples[3] != -0.5f
        || decoder->read(1, samples) != 1 || samples[1] != -0.5f || decoder->read(2, samples) != 0)
        return false;

    const auto floatPath = root.filePath(QStringLiteral("float.wav"));
    const auto loud = littleEndian(std::bit_cast<quint32>(1.25f));
    const auto nan = littleEndian(std::bit_cast<quint32>(std::numeric_limits<float>::quiet_NaN()));
    if (!waveFile(floatPath, 3, 32, loud + nan))
        return false;
    const auto floating = somium::openAudio(floatPath, error);
    return floating && floating->read(0, samples) == 1 && samples[0] == 1.25f && samples[1] == 0;
}

bool writeSoundFont(const QString &path, int periods)
{
    const auto name = [](QByteArray value) {
        return value.leftJustified(20, '\0');
    };
    constexpr quint32 sampleFrames = 2205;
    constexpr quint32 sampleRate = 44100;
    QByteArray samples;
    for (quint32 frame = 0; frame < sampleFrames; ++frame)
        samples += littleEndian(qint16(12000 * std::sin(2 * std::numbers::pi * frame * periods / sampleFrames)));
    samples += QByteArray(92, '\0');
    const auto preset = [&](const char *label, quint16 bank, quint16 index) {
        return name(label) + littleEndian(quint16(0)) + littleEndian(bank) + littleEndian(index)
            + QByteArray(12, '\0');
    };
    const auto variant = [](quint16 operation, quint16 value) {
        return littleEndian(operation) + littleEndian(value);
    };
    const auto instrument = [&](const char *label, quint16 index) {
        return name(label) + littleEndian(index);
    };
    const auto sample = name("Tone") + littleEndian(quint32(0)) + littleEndian(sampleFrames)
        + littleEndian(quint32(0)) + littleEndian(sampleFrames) + littleEndian(sampleRate)
        + QByteArray::fromHex("450000000100");
    const auto info = chunk("LIST", QByteArray("INFO") + chunk("ifil", QByteArray::fromHex("02000100"))
        + chunk("isng", QByteArray("EMU8000\0", 8)) + chunk("INAM", QByteArray("Tone\0", 6)));
    const auto soundData = chunk("LIST", QByteArray("sdta") + chunk("smpl", samples));
    const auto definitions = chunk("LIST", QByteArray("pdta")
        + chunk("phdr", preset("Tone", 0, 0) + preset("Drums", 128, 1) + preset("EOP", 0, 2))
        + chunk("pbag", variant(0, 0) + variant(1, 0) + variant(2, 0))
        + chunk("pmod", QByteArray(10, '\0'))
        + chunk("pgen", variant(41, 0) + variant(41, 0) + variant(0, 0))
        + chunk("inst", instrument("Tone", 0) + instrument("EOI", 1))
        + chunk("ibag", variant(0, 0) + variant(2, 0))
        + chunk("imod", QByteArray(10, '\0'))
        + chunk("igen", variant(54, 1) + variant(53, 0) + variant(0, 0))
        + chunk("shdr", sample + name("EOS") + QByteArray(26, '\0')));
    const auto bank = chunk("RIFF", QByteArray("sfbk") + info + soundData + definitions);
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bank) == bank.size();
}

bool exerciseMidi(const QDir &root)
{
    using namespace somium;
    const auto writeMidi = [](const QString &path, const QByteArray &header, const QList<QByteArray> &tracks) {
        auto data = QByteArray("MThd") + bigEndian(quint32(header.size())) + header;
        for (const auto &track : tracks)
            data += QByteArray("MTrk") + bigEndian(quint32(track.size())) + track;
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
    };
    const auto path = root.filePath(QStringLiteral("Sequence 金属.mid"));
    const auto tempo = QByteArray::fromHex("00ff510307a1208360ff510303d0908360ff2f00");
    const auto notes = QByteArray::fromHex("00ff0304") + QStringLiteral("节A").toUtf8()
        + QByteArray::fromHex("00ff0404") + "Tone" + QByteArray::fromHex("00c00000b00a40817090455a817045008170ff0604")
        + "Half" + QByteArray::fromHex("0090455a8170450000ff2f00");
    const auto malformed = root.filePath(QStringLiteral("truncated.mid"));
    const auto smpte = root.filePath(QStringLiteral("smpte.mid"));
    const auto independent = root.filePath(QStringLiteral("patterns.mid"));
    if (!writeMidi(path, QByteArray::fromHex("0001000201e0"), {tempo, notes})
        || !writeMidi(malformed, QByteArray::fromHex("0000000101e0"), {notes.chopped(1)})
        || !writeMidi(smpte, QByteArray::fromHex("00000001e728"), {QByteArray::fromHex("8768ff070343756500ff2f00")})
        || !writeMidi(independent, QByteArray::fromHex("0002000201e0"), {tempo, notes}))
        return false;
    const auto stats = readMidiFile(path, TagEncoding::Automatic, {}, true);
    const auto clock = readMidiFile(smpte, TagEncoding::Automatic, {});
    const auto patterns = readMidiFile(independent, TagEncoding::Automatic, {}, true);
    if (stats.format != 1 || stats.tracks.size() != 2 || stats.tracks.at(1).name.text != QStringLiteral("节A")
        || stats.tracks.at(1).notes != 2 || stats.tracks.at(1).channels != 1 || stats.frames != 60000
        || stats.markers.size() != 1 || stats.markers.front().label != u"Half" || stats.markers.front().sourceFrame != 30000
        || clock.markers.size() != 1 || clock.markers.front().sourceFrame != 48000
        || patterns.frames != 132000 || patterns.markers.size() != 1 || patterns.markers.front().sourceFrame != 96000
        || readMidiFile(malformed, TagEncoding::Automatic, {}).frames != 0)
        return false;
    const auto metadata = mediaProperties(path, TagEncoding::Automatic, {}, true);
    if (metadata.durationMs != 1250 || metadata.sampleRate != 48000 || metadata.markers.size() != 1
        || std::none_of(metadata.tags.cbegin(), metadata.tags.cend(), [](const MetadataField &field) {
            return field.key == u"midi_track_details" && field.value.toString().contains(u"Tone");
        }))
        return false;

    const auto bank = root.filePath(QStringLiteral("Synth 金属.sf2"));
    const auto alternateBank = root.filePath(QStringLiteral("Alternate.sf2"));
    if (!writeSoundFont(bank, 20) || !writeSoundFont(alternateBank, 50))
        return false;
    const auto original = digest(path);
    const auto missing = root.filePath(QStringLiteral("missing.sf2"));
    setMidiSoundFontPath(missing);
    QString error;
    if (openAudio(path, error) || !error.contains(QDir::toNativeSeparators(missing)))
        return false;
    setMidiSoundFontPath(bank);
    const auto decoder = openAudio(path, error);
    if (!decoder || decoder->stream().frames != 60000 || openAudio(malformed, error) || error.isEmpty()) {
        qCritical().noquote() << error;
        return false;
    }
    std::array<float, 4096> before{}, after{}, repeated{};
    if (decoder->read(0, before) != 2048 || decoder->read(12345, after) != 2048 || decoder->read(12001, repeated) != 2048
        || std::any_of(before.cbegin(), before.cend(), [](float value) { return std::abs(value) > 1e-5f; })
        || std::none_of(after.cbegin(), after.cend(), [](float value) { return std::abs(value) > 0.01f; })
        || !std::equal(repeated.cbegin() + 688, repeated.cend(), after.cbegin(), [](float first, float second) {
            return std::abs(first - second) < 1e-5f;
        }))
        return false;
    const auto cache = root.filePath(QStringLiteral("midi-peaks"));
    const auto peaks = [&] {
        QPromise<WaveformPeaks> promise;
        promise.start();
        extractPeaks(promise, path, cache);
        promise.finish();
        const auto future = promise.future();
        return future.resultCount() > 0 ? future.result() : WaveformPeaks{};
    };
    if (peaks().duration != 1250 || QDir(cache).entryList({QStringLiteral("*.peaks")}, QDir::Files).size() != 1)
        return false;
    setMidiSoundFontPath(alternateBank);
    const auto alternate = openAudio(path, error);
    if (!alternate || alternate->read(12345, repeated) != 2048 || repeated == after || peaks().duration != 1250
        || QDir(cache).entryList({QStringLiteral("*.peaks")}, QDir::Files).size() != 2)
        return false;
    const auto clip = exportClips(path, root, QStringLiteral("MIDI slice"), {{12001, 14049}}, {ClipEncoding::Float32});
    if (!clip.error.isEmpty() || clip.paths.size() != 1 || digest(path) != original)
        return false;
    const auto exported = openWaveAudio(clip.paths.front(), error);
    setMidiSoundFontPath({});
    return exported && exported->stream().frames == 2048 && exported->read(0, repeated) == 2048
        && std::none_of(repeated.cbegin(), repeated.cend(), [](float value) { return !std::isfinite(value); });
}

bool exerciseClipExport(const QDir &root)
{
    const auto path = root.filePath(QStringLiteral("clip-source.wav"));
    if (!waveFile(path, 1, 24, QByteArray::fromHex("000080000040ffff7f0000c0010000ffffff0000200000e0")))
        return false;
    const auto original = digest(path);
    const auto exportRanges = [&](const QList<somium::FrameRange> &ranges, somium::ClipEncoding encoding) {
        return exportClips(path, root, QFileInfo(path).completeBaseName(), ranges, {encoding});
    };
    const auto result = exportRanges({{1, 3}, {3, 4}}, somium::ClipEncoding::Pcm24);
    if (!result.error.isEmpty() || result.paths != QStringList{
            root.filePath(QStringLiteral("clip-source (2).wav")), root.filePath(QStringLiteral("clip-source (3).wav"))})
        return false;

    QString error;
    const auto input = somium::openAudio(path, error);
    const auto clip = somium::openAudio(result.paths.constFirst(), error);
    const auto tail = somium::openAudio(result.paths.constLast(), error);
    std::array<float, 4> expected{};
    std::array<float, 4> actual{};
    if (!input || !clip || !tail || clip->stream().bits != 24 || clip->stream().rate != 48000
        || clip->stream().channels != 2 || clip->stream().frames != 2 || tail->stream().frames != 1
        || input->read(1, expected) != 2 || clip->read(0, actual) != 2 || actual != expected
        || input->read(3, expected) != 1 || tail->read(0, actual) != 1 || actual != expected)
        return false;

    const auto floating = exportRanges({{2, 3}}, somium::ClipEncoding::Float32);
    if (!floating.error.isEmpty() || floating.paths.size() != 1)
        return false;
    const auto floatClip = somium::openAudio(floating.paths.constFirst(), error);
    if (!floatClip || floatClip->stream().bits != 32 || floatClip->stream().frames != 1
        || input->read(2, std::span(expected).first(2)) != 1 || floatClip->read(0, actual) != 1
        || !std::equal(actual.cbegin(), actual.cbegin() + 2, expected.cbegin()))
        return false;

    const auto invalid = exportRanges({{3, 5}}, somium::ClipEncoding::Pcm16);
    return !invalid.error.isEmpty() && invalid.paths.isEmpty() && !original.isEmpty() && digest(path) == original
        && root.entryList({QStringLiteral(".somium-clip-*")}, QDir::Files | QDir::Hidden).isEmpty();
}

bool exerciseClipPreset(const QDir &root)
{
    using namespace somium;
    const auto source = root.filePath(QStringLiteral("tagged-source.wav"));
    const auto title = QStringLiteral("金属 Choir");
    auto metadata = chunk("LIST", QByteArray("INFO") + chunk("INAM", title.toUtf8() + '\0'));
    QByteArray broadcast(602, '\0');
    broadcast.replace(0, 10, "Location A");
    qToLittleEndian(quint64(96000), broadcast.data() + 338);
    qToLittleEndian(quint16(2), broadcast.data() + 346);
    qToLittleEndian(qint16(-1800), broadcast.data() + 412);
    metadata += chunk("bext", broadcast);
    metadata += chunk("iXML", "<BWFXML><PROJECT>Field Tests</PROJECT><TRACK_LIST>"
                              "<TRACK><NAME>Left Plant</NAME></TRACK><TRACK><NAME>Right Plant</NAME></TRACK>"
                              "</TRACK_LIST></BWFXML>");
    QByteArray cues = littleEndian(quint32(3));
    QByteArray labels("adtl");
    for (const auto position : {200, 912, 24001}) {
        cues += littleEndian(quint32(position)) + littleEndian(quint32(0)) + "data"
            + littleEndian(quint64(0)) + littleEndian(quint32(position));
        labels += chunk("labl", littleEndian(quint32(position)) + (position == 912 ? "Clang" : "Outside") + '\0');
    }
    metadata += chunk("cue ", cues) + chunk("LIST", labels);
    constexpr auto sourceRate = 48000;
    QByteArray data(25000 * 4, Qt::Uninitialized);
    for (int frame = 0; frame < 25000; ++frame) {
        const auto low = std::sin(2 * std::numbers::pi * 3000 * frame / sourceRate);
        const auto high = std::sin(2 * std::numbers::pi * 17000 * frame / sourceRate);
        qToLittleEndian(qint16(std::round((0.28 * low + 0.28 * high) * 32768)), data.data() + frame * 4);
        qToLittleEndian(qint16(std::round((0.12 * low + 0.28 * high) * 32768)), data.data() + frame * 4 + 2);
    }
    if (!waveFile(source, 1, 16, data, metadata))
        return false;

    const FrameRange range{500, 24001};
    const auto converted = exportClips(source, root, QStringLiteral("converted"), {range},
                                      {ClipEncoding::Float32, 24000, ClipChannels::Mono, true});
    if (!converted.error.isEmpty() || converted.paths.size() != 1) {
        qCritical().noquote() << converted.error;
        return false;
    }
    const auto path = converted.paths.constFirst();
    QString error;
    const auto decoder = openAudio(path, error);
    if (!decoder)
        return false;
    const auto stream = decoder->stream();
    if (stream.rate != 24000 || stream.channels != 1 || stream.bits != 32 || stream.frames != 11751)
        return false;
    std::array<float, 4800> samples{};
    if (decoder->read(1000, samples) != samples.size())
        return false;
    const auto amplitude = [&](int hz) {
        double cosine = 0;
        double sine = 0;
        for (size_t index = 0; index < samples.size(); ++index) {
            const auto phase = 2 * std::numbers::pi * hz * index / stream.rate;
            cosine += samples[index] * std::cos(phase);
            sine += samples[index] * std::sin(phase);
        }
        return 2 * std::hypot(cosine, sine) / samples.size();
    };
    if (std::abs(amplitude(3000) - 0.2) > 0.002 || amplitude(7000) > 0.002)
        return false;

    const auto wave = readWaveMetadata(path, TagEncoding::Automatic, QStringLiteral("zh-Hans"));
    const auto tag = [](const WaveMetadata &metadata, QByteArrayView label) {
        const auto field = std::find_if(metadata.tags.cbegin(), metadata.tags.cend(), [&](const WaveTag &tag) {
            return label == tag.label;
        });
        return field == metadata.tags.cend() ? QString{} : field->text;
    };
    if (tag(wave, "Title") != title || tag(wave, "Project") != u"Field Tests"
        || tag(wave, "Description") != u"Location A" || tag(wave, "Time Reference") != u"48250"
        || !tag(wave, "Track List").isEmpty() || !tag(wave, "Integrated Loudness").isEmpty()
        || wave.markers.size() != 1 || wave.markers.constFirst().sourceFrame != 206
        || wave.markers.constFirst().label != u"Clang")
        return false;

    const auto keptLayout = exportClips(source, root, QStringLiteral("kept-layout"), {range},
                                       {ClipEncoding::Pcm16, 96000, ClipChannels::Source, true});
    if (keptLayout.paths.size() != 1 || tag(readWaveMetadata(keptLayout.paths.constFirst(), TagEncoding::Automatic, {}),
                                           "Track List") != u"Left Plant\nRight Plant")
        return false;
    const auto stripped = exportClips(source, root, QStringLiteral("stripped"), {range}, {});
    if (stripped.paths.size() != 1)
        return false;
    const auto strippedWave = readWaveMetadata(stripped.paths.constFirst(), TagEncoding::Automatic, {});
    if (!strippedWave.tags.isEmpty() || !strippedWave.markers.isEmpty())
        return false;

    const auto stretched = exportClips(source, root, QStringLiteral("stretched-cue"), {range},
                                      {ClipEncoding::Pcm16, 24000, ClipChannels::Stereo, true}, {0, 0, 200});
    if (stretched.paths.size() != 1)
        return false;
    const auto stretchedWave = readWaveMetadata(stretched.paths.constFirst(), TagEncoding::Automatic, {});
    if (stretchedWave.markers.size() != 1 || stretchedWave.markers.first().sourceFrame != 103
        || tag(stretchedWave, "Time Reference") != u"48250")
        return false;

    const auto mono = root.filePath(QStringLiteral("mono.wav"));
    if (!waveFile(mono, 1, 16, littleEndian(qint16(16384)), {}, 1))
        return false;
    const auto shortClip = exportClips(mono, root, QStringLiteral("short-clip"), {{0, 1}},
                                      {ClipEncoding::Float32, 96000, ClipChannels::Stereo});
    if (shortClip.paths.size() != 1)
        return false;
    const auto shortDecoder = openAudio(shortClip.paths.constFirst(), error);
    std::array<float, 4> upmixed{};
    if (!shortDecoder || shortDecoder->stream().frames != 2 || shortDecoder->stream().channels != 2
        || shortDecoder->read(0, upmixed) != 2 || upmixed[0] != upmixed[1] || upmixed[2] != upmixed[3]
        || upmixed[0] <= 0.3f || upmixed[2] <= 0.3f)
        return false;

    const auto unlabelled = root.filePath(QStringLiteral("unlabelled.wav"));
    const auto frame = littleEndian(qint16(14746)) + littleEndian(qint16(-14746)) + QByteArray(14, '\0');
    if (!waveFile(unlabelled, 1, 16, frame.repeated(400), {}, 9))
        return false;
    const auto stereo = exportClips(unlabelled, root, QStringLiteral("unlabelled-stereo"), {{0, 400}},
                                   {ClipEncoding::Float32, 24000, ClipChannels::Stereo});
    if (stereo.paths.size() != 1)
        return false;
    const auto stereoDecoder = openAudio(stereo.paths.constFirst(), error);
    return stereoDecoder && stereoDecoder->stream().rate == 24000 && stereoDecoder->stream().frames == 200
        && stereoDecoder->stream().channels == 2 && stereoDecoder->read(100, upmixed) == 2
        && std::abs(upmixed[0] - 0.1f) < 0.001f && std::abs(upmixed[1] + 0.1f) < 0.001f;
}

bool exerciseSnapping(const QDir &root)
{
    const auto path = root.filePath(QStringLiteral("snap.wav"));
    const auto stereo = [](qint16 value, int frames) { return littleEndian(value).repeated(2 * frames); };
    if (!waveFile(path, 1, 16, stereo(-8192, 1000) + stereo(8192, 600) + stereo(0, 1400) + stereo(24576, 1800)))
        return false;
    const auto snap = [&](const QList<qint64> &points, somium::WaveformSnap mode) {
        QPromise<QList<qint64>> promise;
        const auto future = promise.future();
        promise.start();
        somium::snapWaveformPoints(promise, path, points, mode);
        promise.finish();
        return future.resultCount() ? future.result() : QList<qint64>{};
    };
    return snap({0, 930, 4800}, somium::WaveformSnap::ZeroCrossing) == QList<qint64>{0, 1000, 4800}
        && snap({2940, 4660}, somium::WaveformSnap::Transient) == QList<qint64>{3000, 4660};
}

somium::WaveformPeaks peaksOf(const QString &source, const QString &cache)
{
    QPromise<somium::WaveformPeaks> promise;
    const auto future = promise.future();
    promise.start();
    somium::extractPeaks(promise, source, cache);
    promise.finish();
    return future.resultCount() > 0 ? future.resultAt(future.resultCount() - 1) : somium::WaveformPeaks{};
}

bool exercisePeaks(const QDir &root, QString &source)
{
    source = root.filePath(QStringLiteral("peaks.wav"));
    const auto cache = root.filePath(QStringLiteral("cache"));
    const auto frame = littleEndian(qint16{16384}) + littleEndian(qint16{-16384});
    if (!waveFile(source, 1, 16, frame.repeated(4800)))
        return false;
    const auto peaks = peaksOf(source, cache);
    if (peaks.channels != 2 || peaks.bins != 4096 || peaks.duration != 100
        || peaks.ranges.constFirst().low != 0.5f || peaks.ranges.at(1).high != -0.5f)
        return false;
    const auto cached = QDir(cache).entryList({QStringLiteral("*.peaks")}, QDir::Files);
    if (cached.size() != 1)
        return false;
    const auto reloaded = peaksOf(source, cache);
    if (reloaded.bins != peaks.bins || reloaded.ranges.at(1).high != -0.5f)
        return false;
    return waveFile(source, 1, 16, frame.repeated(9600)) && peaksOf(source, cache).duration == 200;
}

bool ffmpeg(const QString &program, QStringList arguments)
{
    arguments.insert(0, QStringLiteral("-v"));
    arguments.insert(1, QStringLiteral("error"));
    arguments.insert(2, QStringLiteral("-nostdin"));
    QProcess process;
    process.start(program, arguments);
    if (process.waitForFinished() && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0)
        return true;
    qCritical().noquote() << process.readAllStandardError() << process.errorString();
    return false;
}

bool exerciseMedia(const QDir &root, const QString &program, QString &playbackSource)
{
    constexpr int rate = 48000;
    constexpr int sourceFrames = 294576;
    const auto source = root.filePath(QStringLiteral("reference.wav"));
    QByteArray raw(sourceFrames * 4, Qt::Uninitialized);
    for (int frame = 0; frame < sourceFrames; ++frame) {
        const auto time = double(frame) / rate;
        const auto envelope = 0.25 + 0.75 * (frame % rate) / rate;
        const auto left = static_cast<qint16>(18000 * envelope * std::sin(time * (2700 + 150 * time)));
        const auto right = static_cast<qint16>(15600 * envelope * std::cos(time * (3100 + 185 * time)));
        qToLittleEndian(left, raw.data() + frame * 4);
        qToLittleEndian(right, raw.data() + frame * 4 + 2);
    }
    if (!waveFile(source, 1, 16, raw))
        return false;

    const std::array formats = {
        std::pair{QStringLiteral("flac"), QStringLiteral("flac")},
        std::pair{QStringLiteral("mp3"), QStringLiteral("libmp3lame")},
        std::pair{QStringLiteral("ogg"), QStringLiteral("libvorbis")},
        std::pair{QStringLiteral("opus"), QStringLiteral("libopus")},
        std::pair{QStringLiteral("aac"), QStringLiteral("aac")},
        std::pair{QStringLiteral("m4a"), QStringLiteral("aac")},
        std::pair{QStringLiteral("aiff"), QStringLiteral("pcm_s24be")},
        std::pair{QStringLiteral("wv"), QStringLiteral("wavpack")},
    };
    const auto cache = root.filePath(QStringLiteral("media-cache"));
    for (const auto &[extension, codec] : formats) {
        const auto path = root.filePath(QStringLiteral("声音.") + extension);
        const auto referencePath = path + QStringLiteral(".f32");
        if (!ffmpeg(program, {QStringLiteral("-i"), source, QStringLiteral("-c:a"), codec,
                    QStringLiteral("-metadata"), QStringLiteral("artist=金属, Artist"), path})
            || !ffmpeg(program, {QStringLiteral("-i"), path, QStringLiteral("-f"), QStringLiteral("f32le"), referencePath}))
            return false;
        QFile referenceFile(referencePath);
        if (!referenceFile.open(QIODevice::ReadOnly))
            return false;
        const auto reference = referenceFile.readAll();
        const qint64 available = reference.size() / (sizeof(float) * 2);
        const qint64 expectedFrames = extension == QStringLiteral("m4a") ? sourceFrames : available;
        if (expectedFrames < sourceFrames - 1024 || expectedFrames > sourceFrames + 2048 || available < expectedFrames)
            return false;

        const auto verify = [&](somium::AudioDecoder &decoder, qint64 offset, std::span<float> samples,
                                double tolerance) {
            const auto expectedCount = qMin<qint64>(samples.size() / 2, expectedFrames - offset);
            const int count = decoder.read(offset, samples);
            if (count != expectedCount) {
                qCritical() << extension << "at frame" << offset << "read" << count << "expected" << expectedCount;
                return false;
            }
            for (int sample = 0; sample < count * 2; ++sample) {
                const auto bits = qFromLittleEndian<quint32>(reference.constData() + (offset * 2 + sample) * sizeof(float));
                const auto expected = std::bit_cast<float>(bits);
                if (!std::isfinite(samples[sample]) || std::abs(expected - samples[sample]) > tolerance) {
                    qCritical() << extension << "at frame" << offset + sample / 2 << "channel" << sample % 2
                                << "decoded" << samples[sample] << "expected" << expected;
                    return false;
                }
            }
            return true;
        };

        QString error;
        auto decoder = somium::openAudio(path, error);
        if (!decoder) {
            qCritical().noquote() << path << error;
            return false;
        }
        const auto stream = decoder->stream();
        if (stream.rate != rate || stream.channels != 2
            || (extension == QStringLiteral("aiff") && stream.bits != 24))
            return false;
        const auto tags = somium::mediaProperties(path, somium::TagEncoding::Automatic, QStringLiteral("zh-Hans"));
        if (tags.codec.isEmpty() || tags.sampleRate != rate || tags.channels != 2)
            return false;
        if (extension == QStringLiteral("flac") || extension == QStringLiteral("mp3")
            || extension == QStringLiteral("ogg") || extension == QStringLiteral("opus")
            || extension == QStringLiteral("m4a")) {
            const auto artist = std::find_if(tags.tags.cbegin(), tags.tags.cend(), [](const somium::MetadataField &field) {
                return field.key == QStringLiteral("artist");
            });
            if (artist == tags.tags.cend() || artist->value.toString() != QStringLiteral("金属, Artist")) {
                qCritical() << extension << "artist metadata missing";
                return false;
            }
        }
        if (extension == QStringLiteral("flac")) {
            const auto extracted = exportClips(path, root, QStringLiteral("flac-extracted"), {{2000, 2200}},
                                               {somium::ClipEncoding::Pcm24, 44100, somium::ClipChannels::Source, true});
            if (extracted.paths.size() != 1)
                return false;
            const auto wave = somium::readWaveMetadata(extracted.paths.constFirst(), somium::TagEncoding::Automatic, {});
            if (wave.sampleRate != 44100 || wave.channels != 2
                || std::none_of(wave.tags.cbegin(), wave.tags.cend(), [](const somium::WaveTag &tag) {
                    return QByteArrayView(tag.label) == "Artist" && tag.text == u"金属, Artist";
                }))
                return false;
        }
        std::vector<float> samples(1126);
        for (qint64 offset = 0; offset < expectedFrames; offset += samples.size() / 2) {
            if (!verify(*decoder, offset, samples, 0.0001))
                return false;
        }
        if (decoder->read(expectedFrames, samples) != 0 || decoder->stream().frames != expectedFrames
            || !decoder->stream().exactFrames) {
            qCritical() << extension << "end of stream" << decoder->stream().frames << "expected" << expectedFrames;
            return false;
        }
        for (const auto offset : {qint64(0), qint64(201234), qint64(133794), qint64(832), expectedFrames - 97}) {
            const auto tolerance = extension == QStringLiteral("m4a") ? 0.02 : 0.002;
            if (!verify(*decoder, offset, samples, tolerance))
                return false;
        }
        const auto peaks = peaksOf(path, cache);
        if (peaks.channels != 2 || peaks.bins <= 0 || peaks.duration != expectedFrames * 1000 / rate
            || peaks.ranges.constLast().low == peaks.ranges.constLast().high) {
            qCritical() << extension << "waveform" << peaks.duration << "expected" << expectedFrames * 1000 / rate;
            return false;
        }
        if (extension == QStringLiteral("mp3")) {
            playbackSource = path;
            // A corrupt frame near the end must not fail the whole stream or
            // blank the waveform; decoding stops after the last good frame.
            const auto cut = root.filePath(QStringLiteral("corrupt.mp3"));
            if (!QFile::copy(path, cut))
                return false;
            QFile cutFile(cut);
            if (!cutFile.open(QIODevice::ReadWrite) || !cutFile.seek(cutFile.size() * 9 / 10)
                || cutFile.write(QByteArray(1024, '\0')) != 1024)
                return false;
            cutFile.close();
            QString cutError;
            const auto cutDecoder = somium::openAudio(cut, cutError);
            if (!cutDecoder)
                return false;
            std::vector<float> cutSamples(8192);
            qint64 cutPosition = 0;
            int cutRead = 0;
            while ((cutRead = cutDecoder->read(cutPosition, cutSamples)) > 0)
                cutPosition += cutRead;
            const auto cutPeaks = peaksOf(cut, cache);
            if (cutRead < 0 || cutPosition <= 0 || cutPeaks.bins <= 0 || cutPeaks.frames.end <= 0)
                return false;
        }
    }
    return true;
}

bool exerciseAdditionalFormats(const QDir &root, const QString &program)
{
    const auto source = root.filePath(QStringLiteral("reference.wav"));
    struct Format {
        const char *filename;
        const char *codec;
        const char *muxer;
        bool video;
    };
    constexpr std::array formats = {
        Format{"alac.m4a", "alac", "ipod", false}, Format{"true-audio.tta", "tta", "tta", false},
        Format{"windows-media.wma", "wmav2", "asf", false},
        Format{"video.mp4", "aac", "mp4", true}, Format{"video.mkv", "flac", "matroska", true},
        Format{"video.webm", "libopus", "webm", true},
    };
    for (const auto &[filename, codec, muxer, video] : formats) {
        const auto path = root.filePath(QString::fromLatin1(filename));
        QStringList arguments{QStringLiteral("-i"), source};
        if (video) {
            arguments += {QStringLiteral("-f"), QStringLiteral("lavfi"), QStringLiteral("-i"),
                QStringLiteral("color=size=32x32:rate=4:duration=6.137"), QStringLiteral("-map"),
                QStringLiteral("1:v"), QStringLiteral("-map"), QStringLiteral("0:a"), QStringLiteral("-c:v"),
                QString::fromLatin1(muxer) == u"webm" ? QStringLiteral("libvpx-vp9") : QStringLiteral("mpeg4")};
        }
        arguments += {QStringLiteral("-c:a"), QString::fromLatin1(codec), QStringLiteral("-f"),
            QString::fromLatin1(muxer), path};
        if (!ffmpeg(program, arguments))
            return false;
        QString error;
        auto decoder = somium::openAudio(path, error);
        if (!decoder || decoder->stream().rate != 48000 || decoder->stream().channels != 2
            || decoder->stream().frames < 280000) {
            qCritical().noquote() << path << error;
            return false;
        }
        std::array<float, 1024> samples{};
        if (decoder->read(48000, samples) != 512
            || std::none_of(samples.cbegin(), samples.cend(), [](float sample) { return std::abs(sample) > 0.05f; }))
            return false;
        const auto properties = somium::mediaProperties(path, somium::TagEncoding::Automatic, QStringLiteral("en"));
        if (properties.codec.isEmpty() || properties.sampleRate != 48000 || properties.channels != 2)
            return false;
    }

    // A container with only video has no audio stream. The decoder must say
    // so instead of leaving the caller to show an unexplained blank waveform.
    const auto videoOnly = root.filePath(QStringLiteral("video-only.mp4"));
    if (!ffmpeg(program, {QStringLiteral("-f"), QStringLiteral("lavfi"), QStringLiteral("-i"),
                QStringLiteral("color=size=32x32:rate=4:duration=2"), QStringLiteral("-c:v"),
                QStringLiteral("mpeg4"), QStringLiteral("-an"), QStringLiteral("-f"), QStringLiteral("mp4"), videoOnly}))
        return false;
    QString videoOnlyError;
    if (somium::openAudio(videoOnly, videoOnlyError) || !videoOnlyError.contains(QStringLiteral("no audio track"))) {
        qCritical().noquote() << videoOnly << videoOnlyError;
        return false;
    }
    return true;
}

bool writeFixture(const QString &path, const QByteArray &contents)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

bool hasTag(const somium::MediaProperties &metadata, const QString &key, const QString &value)
{
    return std::any_of(metadata.tags.cbegin(), metadata.tags.cend(), [&](const somium::MetadataField &field) {
        return field.key == key && field.value.toString() == value;
    });
}

bool exerciseApe(const QDir &root, const QString &fixturePath)
{
    using namespace somium;
    constexpr qint64 silenceFrames = 147456;
    constexpr qint64 frames = silenceFrames + 96 + 33;
    QFile fixture(fixturePath);
    const auto source = root.filePath(QStringLiteral("脉冲.ape"));
    if (!fixture.open(QIODevice::ReadOnly) || !writeFixture(source, QByteArray::fromBase64(fixture.readAll())))
        return false;
    QString error;
    auto decoder = openAudio(source, error);
    if (!decoder) {
        qCritical().noquote() << source << error;
        return false;
    }
    const auto stream = decoder->stream();
    const auto metadata = mediaProperties(source, TagEncoding::Automatic, {});
    if (stream.rate != 48000 || stream.channels != 2 || stream.bits != 16 || stream.frames != frames || !stream.exactFrames
        || metadata.sampleRate != stream.rate || metadata.channels != stream.channels || metadata.bits != stream.bits
        || metadata.durationMs != stream.durationMs() || metadata.lossless != true
        || !hasTag(metadata, QStringLiteral("artist"), QStringLiteral("金属"))
        || !hasTag(metadata, QStringLiteral("title"), QStringLiteral("Somium pulses"))) {
        qCritical().noquote() << source << "APE metadata mismatch";
        return false;
    }

    std::array<float, 514> samples{};
    for (const auto offset : {silenceFrames - 31, qint64(0), silenceFrames + 12, qint64(73697), frames - 16}) {
        const auto expectedCount = qMin<qint64>(samples.size() / 2, frames - offset);
        if (decoder->read(offset, samples) != expectedCount) {
            qCritical().noquote() << source << "APE read length mismatch at frame" << offset;
            return false;
        }
        for (int frame = 0; frame < expectedCount; ++frame) {
            const auto position = offset + frame;
            const auto left = position < silenceFrames ? 0.0f : position < silenceFrames + 96 ? 0.25f : -0.25f;
            if (samples[frame * 2] != left || samples[frame * 2 + 1] != -left / 2) {
                qCritical().noquote() << source << "APE sample mismatch at frame" << position;
                return false;
            }
        }
    }
    const auto peaks = peaksOf(source, root.filePath(QStringLiteral("ape-peaks")));
    return decoder->read(frames, samples) == 0 && decoder->stream().exactFrames
        && peaks.channels == 2 && peaks.frames.end == frames && peaks.duration == stream.durationMs();
}

std::array<std::pair<const char *, QByteArray>, 4> trackerFixtures()
{
    const QByteArray title("Somium tones");
    const QByteArray sampleName("Sine 32");
    QByteArray sample;
    QByteArray deltas;
    int previous = 0;
    for (int index = 0; index < 32; ++index) {
        const int value = qRound(110 * std::sin(2 * std::numbers::pi * index / 32));
        sample.append(static_cast<char>(value));
        deltas.append(static_cast<char>(value - previous));
        previous = value;
    }

    QByteArray mod(1084 + 1024, '\0');
    mod.replace(0, title.size(), title);
    mod.replace(20, sampleName.size(), sampleName);
    mod.replace(42, 8, QByteArray::fromHex("0010004000000010"));
    mod[950] = 1;
    mod.replace(1080, 4, "M.K.");
    mod.replace(1084, 4, QByteArray::fromHex("01ac1000"));
    mod.replace(1084 + 32 * 16, 4, QByteArray::fromHex("01401000"));
    mod += sample;

    QByteArray xm(336, '\0');
    xm.replace(0, 17, "Extended Module: ");
    xm.replace(17, title.size(), title);
    xm[37] = 26;
    xm.replace(38, 14, "Somium fixture");
    xm.replace(58, 22, QByteArray::fromHex("04011401000001000000020001000100010006007d00"));
    QByteArray xmPattern(128, '\x80');
    xmPattern.replace(0, 1, QByteArray::fromHex("3101000000"));
    xmPattern.replace(68, 1, QByteArray::fromHex("3801000000"));
    QByteArray xmInstrument(263, '\0');
    xmInstrument.replace(0, 4, littleEndian(quint32(263)));
    xmInstrument.replace(4, sampleName.size(), sampleName);
    xmInstrument.replace(27, 6, QByteArray::fromHex("010028000000"));
    const auto xmSample = QByteArray::fromHex("200000000000000020000000400001800000")
        + sampleName.leftJustified(22, '\0');
    xm += QByteArray::fromHex("09000000004000") + littleEndian(quint16(xmPattern.size()))
        + xmPattern + xmInstrument + xmSample + deltas;

    QByteArray it(208, '\0');
    it.replace(0, 4, "IMPM");
    it.replace(4, title.size(), title);
    it.replace(32, 22, QByteArray::fromHex("020000000100010014021402010000008030067d8000"));
    it.replace(64, 64, QByteArray(1, 32) + QByteArray(63, '\xff'));
    it.replace(128, 64, QByteArray(64, 64));
    it.replace(192, 10, QByteArray::fromHex("00ffd000000020010000"));
    QByteArray itSample(80, '\0');
    itSample.replace(0, 4, "IMPS");
    itSample.replace(17, 3, QByteArray::fromHex("401140"));
    itSample.replace(20, sampleName.size(), sampleName);
    itSample[46] = 1;
    itSample.replace(48, 28, QByteArray::fromHex("200000000000000020000000ab200000000000000000000080010000"));
    const auto itPattern = QByteArray::fromHex("8103310100") + QByteArray(31, '\0')
        + QByteArray::fromHex("8103380100") + QByteArray(31, '\0');
    it += itSample + littleEndian(quint16(itPattern.size())) + QByteArray::fromHex("400000000000") + itPattern;
    it = it.leftJustified(384, '\0') + sample;

    QByteArray s3m(112, '\0');
    s3m.replace(0, title.size(), title);
    s3m.replace(28, 2, QByteArray::fromHex("1a10"));
    s3m.replace(32, 23, QByteArray::fromHex("0200010001000000201301005343524d40067db0000000"));
    s3m.replace(64, 32, QByteArray(1, '\0') + QByteArray(31, '\xff'));
    s3m.replace(96, 6, QByteArray::fromHex("00ff07000c00"));
    QByteArray s3mSample(80, '\0');
    s3mSample[0] = 1;
    s3mSample.replace(14, 22, QByteArray::fromHex("120020000000000000002000000040000001ab200000"));
    s3mSample.replace(48, sampleName.size(), sampleName);
    s3mSample.replace(76, 4, "SCRS");
    const auto s3mPattern = QByteArray::fromHex("20400100") + QByteArray(31, '\0')
        + QByteArray::fromHex("20470100") + QByteArray(31, '\0');
    s3m += s3mSample + littleEndian(quint16(s3mPattern.size())) + s3mPattern;
    s3m = s3m.leftJustified(288, '\0') + sample;
    return {{{"mod", mod}, {"xm", xm}, {"it", it}, {"s3m", s3m}}};
}

bool exerciseTrackers(const QDir &root)
{
    using namespace somium;
    for (const auto &[extension, data] : trackerFixtures()) {
        const auto source = root.filePath(QStringLiteral("音色.") + QString::fromLatin1(extension));
        if (!writeFixture(source, data))
            return false;
        QString error;
        auto decoder = openAudio(source, error);
        if (!decoder) {
            qCritical().noquote() << source << error;
            return false;
        }
        const auto stream = decoder->stream();
        const auto metadata = mediaProperties(source, TagEncoding::Automatic, {});
        if (stream.rate != 48000 || stream.channels != 2 || metadata.sampleRate != stream.rate
            || metadata.channels != stream.channels || metadata.durationMs < 7500 || metadata.durationMs > 7900
            || metadata.codec != QStringLiteral("Tracker module") || metadata.lossless || metadata.bitrate
            || !hasTag(metadata, QStringLiteral("title"), QStringLiteral("Somium tones"))) {
            qCritical().noquote() << source << "tracker metadata mismatch";
            return false;
        }
        std::vector<float> sequential(48000 * 9 * 2);
        qint64 frames = 0;
        for (int count = 1; count > 0 && frames * 2 < std::ssize(sequential); frames += qMax(0, count)) {
            count = decoder->read(frames, std::span(sequential).subspan(frames * 2));
            if (count < 0)
                return false;
        }
        const auto audible = [&](qint64 offset) {
            return std::any_of(sequential.cbegin() + offset * 2, sequential.cbegin() + (offset + 4096) * 2,
                               [](float value) { return std::abs(value) > 0.015f; });
        };
        if (!decoder->stream().exactFrames || frames < 360000 || frames > 390000
            || !audible(1000) || !audible(200000)) {
            qCritical().noquote() << source << "unexpected tracker output length or silence";
            return false;
        }
        std::array<float, 1024> samples{};
        for (const auto offset : {qint64(0), qint64(192003), qint64(1381), frames - 93}) {
            const auto count = qMin<qint64>(samples.size() / 2, frames - offset);
            if (decoder->read(offset, samples) != count
                || !std::equal(samples.cbegin(), samples.cbegin() + count * 2, sequential.cbegin() + offset * 2)) {
                qCritical().noquote() << source << "tracker seek mismatch at frame" << offset;
                return false;
            }
        }
        const auto peaks = peaksOf(source, root.filePath(QStringLiteral("tracker-peaks")));
        if (peaks.channels != 2 || peaks.frames.end != frames || peaks.duration != decoder->stream().durationMs())
            return false;
    }
    return true;
}

bool exerciseDsdFormats(const QDir &root, const QString &program)
{
    using namespace somium;
    constexpr quint32 dsdRate = 2822400;
    constexpr quint32 blockSize = 4096;
    // Longer than the one-second seek preroll, so the final comparisons below
    // exercise the timestamp-seek path instead of a straight decode.
    constexpr quint32 blocks = 320;
    constexpr qint64 frames = blockSize * blocks - 321;
    std::array<QByteArray, 2> planar{QByteArray(blockSize * blocks, '\0'), QByteArray(blockSize * blocks, '\0')};
    QByteArray interleaved(frames * 2, Qt::Uninitialized);
    for (int channel = 0; channel < 2; ++channel) {
        const auto phaseStep = 2 * std::numbers::pi * (channel == 0 ? 1200 : 1800) / dsdRate;
        double error = 0;
        for (qint64 frame = 0; frame < frames; ++frame) {
            quint8 little = 0;
            quint8 big = 0;
            for (int bit = 0; bit < 8; ++bit) {
                error += 0.55 * std::sin(phaseStep * (frame * 8 + bit));
                if (error >= 0) {
                    error -= 1;
                    little |= 1 << bit;
                    big |= 0x80 >> bit;
                } else {
                    error += 1;
                }
            }
            planar[channel][frame] = static_cast<char>(little);
            interleaved[frame * 2 + channel] = static_cast<char>(big);
        }
    }
    const auto waveChunk = [](const char *id, const QByteArray &data) {
        return QByteArray(id, 4) + littleEndian(quint64(data.size() + 12)) + data;
    };
    const auto iffChunk = [](const char *id, const QByteArray &data) {
        return QByteArray(id, 4) + bigEndian(quint64(data.size())) + data + QByteArray(data.size() % 2, '\0');
    };
    const auto write = [](const QString &path, const QByteArray &bytes) {
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
    };
    QByteArray blockAudio;
    for (quint32 block = 0; block < blocks; ++block) {
        for (const auto &channel : planar)
            blockAudio.append(channel.constData() + block * blockSize, blockSize);
    }
    const auto dsf = root.filePath(QStringLiteral("tones.dsf"));
    const auto dsfData = waveChunk("DSD ", littleEndian(quint64(92 + blockAudio.size())) + littleEndian(quint64(0)))
        + waveChunk("fmt ", QByteArray::fromHex("01000000000000000200000002000000") + littleEndian(dsdRate)
            + littleEndian(quint32(1)) + littleEndian(quint64(frames * 8)) + littleEndian(blockSize) + littleEndian(quint32(0)))
        + waveChunk("data", blockAudio);
    const auto truncated = root.filePath(QStringLiteral("truncated.dsf"));
    QString invalidError;
    if (!write(dsf, dsfData) || !write(truncated, dsfData.chopped(blockSize)) || openAudio(truncated, invalidError)
        || invalidError.isEmpty())
        return false;
    const auto dff = root.filePath(QStringLiteral("tones.dff"));
    if (!write(dff, iffChunk("FRM8", QByteArray("DSD ") + iffChunk("FVER", QByteArray::fromHex("01000000"))
        + iffChunk("PROP", QByteArray("SND ") + iffChunk("FS  ", bigEndian(dsdRate))
            + iffChunk("CHNL", bigEndian(quint16(2)) + "SLFTSRGT")
            + iffChunk("CMPR", QByteArray("DSD \x03" "DSD", 8))) + iffChunk("DSD ", interleaved))))
        return false;

    for (const auto &path : {dsf, dff}) {
        const auto expectedPath = path + QStringLiteral(".f32");
        if (!ffmpeg(program, {QStringLiteral("-i"), path, QStringLiteral("-f"), QStringLiteral("f32le"), expectedPath}))
            return false;
        QFile reference(expectedPath);
        if (!reference.open(QIODevice::ReadOnly))
            return false;
        const auto expected = reference.readAll();
        QString error;
        auto decoder = openAudio(path, error);
        if (!decoder || expected.size() != frames * 2 * sizeof(float)) {
            qCritical().noquote() << path << error;
            return false;
        }
        const auto stream = decoder->stream();
        const auto metadata = mediaProperties(path, TagEncoding::Automatic, {});
        if (stream.rate != dsdRate / 8 || stream.bits != 1 || stream.channels != 2 || stream.frames != frames
            || (path == dsf && !stream.exactFrames) || metadata.bits != 1 || metadata.sampleRate != stream.rate
            || metadata.durationMs != stream.durationMs())
            return false;
        std::array<float, 1546> samples{};
        const auto compare = [&](qint64 offset) {
            const auto count = qMin<qint64>(samples.size() / 2, frames - offset);
            if (decoder->read(offset, samples) != count)
                return false;
            for (int sample = 0; sample < count * 2; ++sample) {
                const auto bits = qFromLittleEndian<quint32>(expected.constData() + (offset * 2 + sample) * sizeof(float));
                if (!std::isfinite(samples[sample]) || std::abs(samples[sample] - std::bit_cast<float>(bits)) > 1e-6f)
                    return false;
            }
            return true;
        };
        if (!compare(0) || !compare(52033) || !compare(1391) || !compare(frames - 93)
            || decoder->read(frames, samples) != 0 || !decoder->stream().exactFrames
            || peaksOf(path, root.filePath(QStringLiteral("dsd-peaks"))).frames.end != frames) {
            qCritical().noquote() << path << "PCM, seek, or waveform mismatch";
            return false;
        }
    }
    return true;
}

bool exercisePlayback(const QString &source)
{
    somium::Playback playback(nullptr);
    QEventLoop eventLoop;
    bool submitted = false;
    bool completed = false;
    bool receivedSpectrum = false;
    playback.setSpectrumEnabled(true);
    QObject::connect(&playback, &somium::Playback::started, &eventLoop, [&](quint64 request) {
        submitted = request == playback.request();
    });
    QObject::connect(&playback, &somium::Playback::ended, &eventLoop, [&](quint64 request) {
        completed = request == playback.request();
        eventLoop.quit();
    });
    QObject::connect(&playback, &somium::Playback::failed, &eventLoop, [&](quint64, const QString &error) {
        qCritical().noquote() << error;
        eventLoop.quit();
    });
    QObject::connect(&playback, &somium::Playback::spectrumChanged, &eventLoop,
                     [&](quint64 request, const somium::SpectrumFrame &spectrum) {
        if (request == playback.request() && spectrum.sampleRate > 0 && !spectrum.power.isEmpty())
            receivedSpectrum = true;
    });
    QTimer::singleShot(9000, &eventLoop, &QEventLoop::quit);
    playback.audition(source);
    eventLoop.exec();
    if (!submitted || !completed)
        return false;

    bool stayedInRegion = true;
    int observations = 0;
    completed = false;
    QObject::connect(&playback, &somium::Playback::progress, &eventLoop,
                     [&](quint64 request, qint64 position, float, bool) {
        if (request == playback.request()) {
            ++observations;
            stayedInRegion = stayedInRegion && position >= 50 && position < 100;
        }
    });
    QTimer::singleShot(350, &eventLoop, &QEventLoop::quit);
    playback.setLoopRegion(50, 100);
    playback.audition(source);
    eventLoop.exec();
    if (completed || !stayedInRegion || observations <= 3 || !receivedSpectrum)
        return false;

    observations = 0;
    playback.setSelectionLoop({2501, 2521});
    const auto selectionProgress = QObject::connect(&playback, &somium::Playback::progress, &eventLoop,
        [&](quint64 request, qint64 position, float, bool) {
            if (request == playback.request() && position != 52)
                stayedInRegion = false;
        });
    QTimer::singleShot(350, &eventLoop, &QEventLoop::quit);
    playback.audition(source);
    eventLoop.exec();
    QObject::disconnect(selectionProgress);
    return !completed && stayedInRegion && observations > 3;
}

bool exerciseMonitoring()
{
    using namespace somium;
    MonitorProcessor processor;
    processor.reset(48000, 2);
    MonitorSettings settings;
    const std::array input{0.75f, -0.25f};
    if (processor.process(input) != input)
        return false;
    const auto matches = [&](std::array<float, 2> expected) {
        processor.configure(settings);
        const auto result = processor.process(input);
        return std::abs(result[0] - expected[0]) < 1e-6f && std::abs(result[1] - expected[1]) < 1e-6f;
    };
    settings.mode = MonitorMode::MonoSum;
    if (!matches({0.25f, 0.25f}))
        return false;
    settings.mode = MonitorMode::Difference;
    if (!matches({0.5f, 0.5f}))
        return false;
    settings.mode = MonitorMode::MidSide;
    if (!matches({0.25f, 0.5f}))
        return false;
    settings.invertLeft = true;
    if (!matches({-0.5f, -0.25f}))
        return false;
    settings.invertRight = true;
    settings.dimEnabled = true;
    const auto dim12 = std::pow(10.0f, -12 / 20.0f);
    if (!matches({-0.25f * dim12, -0.5f * dim12}))
        return false;
    settings.dimLevel = MonitorDim::Minus20;
    if (!matches({-0.025f, -0.05f}))
        return false;

    processor.configure({.crossfeed = true});
    for (const int rate : {44100, 48000, 96000}) {
        processor.reset(rate, 2);
        const auto impulse = processor.process({1, 0});
        const auto tail = processor.process({0, 0});
        if (impulse[0] < 0.8f || impulse[1] <= 0 || tail[0] != 0 || tail[1] <= 0 || tail[1] >= impulse[1])
            return false;
        std::array<float, 2> centered;
        for (int frame = 0; frame < rate / 100; ++frame)
            centered = processor.process({0.5f, 0.5f});
        if (std::abs(centered[0] - 0.5f) > 1e-6f || std::abs(centered[1] - 0.5f) > 1e-6f)
            return false;
        processor.reset(rate, 2);
        if (processor.process({0, 0}) != std::array{0.0f, 0.0f})
            return false;
    }
    processor.reset(48000, 1);
    if (processor.process(input) != std::array{0.25f, 0.25f})
        return false;
    processor.configure({.mode = MonitorMode::MidSide});
    return processor.process(input) == std::array{0.25f, 0.25f};
}

bool exerciseTriggeredSlice(const QString &source, const somium::AudioOutputSettings &output = {},
                           const QString &expectedBackend = {})
{
    using namespace somium;
    Playback playback(nullptr);
    playback.setOutputSettings(output);
    QEventLoop loop;
    QString error;
    auto decoder = openAudio(source, error);
    if (!decoder || decoder->stream().frames < 6000)
        return false;
    const auto rate = decoder->stream().rate;
    decoder.reset();
    playback.setLoop(true);
    playback.setSelectionLoop({500, 700});
    bool started = false;
    bool ended = false;
    bool correctPosition = true;
    bool correctRoute = expectedBackend.isEmpty();
    qint64 finalPosition = -1;
    constexpr FrameRange slice{3333, 5501};
    QObject::connect(&playback, &Playback::started, &loop, [&](quint64) { started = true; });
    QObject::connect(&playback, &Playback::outputRoutingChanged, &loop,
                     [&](quint64, int channels, const QString &, const QString &backend) {
        if (channels > 0 && backend == expectedBackend)
            correctRoute = true;
    });
    QObject::connect(&playback, &Playback::progress, &loop, [&](quint64, qint64 position, float, bool) {
        correctPosition &= position >= slice.first * 1000 / rate && position <= slice.end * 1000 / rate;
        finalPosition = position;
    });
    QObject::connect(&playback, &Playback::ended, &loop, [&](quint64) { ended = true; loop.quit(); });
    QObject::connect(&playback, &Playback::failed, &loop, [&](quint64, const QString &failure) {
        qCritical().noquote() << failure;
        loop.quit();
    });
    QTimer::singleShot(3000, &loop, &QEventLoop::quit);
    playback.trigger(source, slice, {}, true);
    loop.exec();
    return started && ended && correctPosition && correctRoute && finalPosition == slice.end * 1000 / rate;
}

#ifdef Q_OS_LINUX
bool exerciseAlsaOutput(const QDir &root)
{
    using namespace somium;
    const auto source = root.filePath(QStringLiteral("alsa-source.wav"));
    const auto frame = littleEndian(qint16{16384}) + littleEndian(qint16{-16384});
    if (!waveFile(source, 1, 16, frame.repeated(6000)))
        return false;

    const auto capture = root.filePath(QStringLiteral("capture.raw"));
    auto escapedPath = capture.toUtf8();
    escapedPath.replace("\\", "\\\\").replace("\"", "\\\"");
    QFile configuration(root.filePath(QStringLiteral("asound.conf")));
    const auto config = QByteArray("pcm.somium_fixture {\n type file\n slave.pcm { type null }\n file \"")
        + escapedPath + "\"\n format \"raw\"\n}\n";
    if (!configuration.open(QIODevice::WriteOnly) || configuration.write(config) != config.size())
        return false;
    configuration.close();
    qputenv("ALSA_CONFIG_PATH", QFile::encodeName(configuration.fileName()));
    if (!exerciseTriggeredSlice(source, {.backend = AudioBackend::Alsa,
                                         .devices = {{AudioBackend::Alsa, QStringLiteral("somium_fixture")}}},
                                QStringLiteral("ALSA")))
        return false;

    QFile output(capture);
    constexpr int frames = 5501 - 3333;
    std::array<float, frames * 2> samples;
    if (!output.open(QIODevice::ReadOnly) || output.size() != sizeof(samples)
        || output.read(reinterpret_cast<char *>(samples.data()), sizeof(samples)) != sizeof(samples))
        return false;
    for (int index = 0; index < frames; ++index) {
        const auto edge = std::min({index, frames - 1 - index, 144});
        const auto expected = 0.5f * (float(edge) / 144);
        if (samples[index * 2] != expected || samples[index * 2 + 1] != -expected)
            return false;
    }
    return true;
}
#elif defined(Q_OS_WIN)
bool exerciseWindowsOutput(const QDir &root, somium::AudioBackend backend, const QString &expectedBackend)
{
    const auto source = root.filePath(QStringLiteral("windows-output.wav"));
    const auto frame = littleEndian(qint16{16384}) + littleEndian(qint16{-16384});
    return waveFile(source, 1, 16, frame.repeated(6000))
        && exerciseTriggeredSlice(source, {.backend = backend}, expectedBackend);
}
#endif

// Prints what a backend module offers so the list can be checked against the
// machine's own view. The module must open its default entry first, name it,
// and give every other entry a stable id.
bool exerciseOutputDevices(const QString &option)
{
    using namespace somium;
    const auto backends = std::array{
        std::tuple{"qt", AudioBackend::Qt},
        std::tuple{"pipewire", AudioBackend::PipeWire},
        std::tuple{"alsa", AudioBackend::Alsa},
        std::tuple{"jack", AudioBackend::Jack},
        std::tuple{"wasapi-shared", AudioBackend::WasapiShared},
        std::tuple{"wasapi-exclusive", AudioBackend::WasapiExclusive},
        std::tuple{"directsound", AudioBackend::DirectSound},
        std::tuple{"asio", AudioBackend::Asio},
    };
    for (const auto &[name, backend] : backends) {
        if (option != QLatin1StringView(name))
            continue;
        const auto devices = listOutputDevices(backend);
        if (devices.isEmpty() || !devices.first().id.isEmpty() || devices.first().label.isEmpty()) {
            qCritical("The %s module returned no default device entry.", name);
            return false;
        }
        QSet<QString> ids;
        for (const auto &device : devices) {
            if (device.label.isEmpty() || ids.contains(device.id)
                || (!device.id.isEmpty() && device.id.contains(QChar::Null))) {
                qCritical("The %s device list is malformed.", name);
                return false;
            }
            ids.insert(device.id);
            qInfo().noquote() << QStringLiteral("%1\t%2").arg(device.id.isEmpty() ? QStringLiteral("(default)")
                                                                                  : device.id, device.label);
        }
        return true;
    }
    return false;
}

bool exerciseLoudness()
{
    using namespace somium;
    constexpr int rate = 48000;
    constexpr int blockFrames = 701;
    std::array<float, blockFrames * 2> samples{};
    const auto tone = [&](LoudnessMeter &meter, int seconds, double peakDb, double rightPhase = 0) {
        const auto gain = std::pow(10.0, peakDb / 20);
        for (int first = 0; first < seconds * rate; first += blockFrames) {
            const auto count = std::min(blockFrames, seconds * rate - first);
            for (int index = 0; index < count; ++index) {
                const auto phase = 2 * std::numbers::pi * ((first + index) % 48) / 48;
                samples[index * 2] = static_cast<float>(gain * std::sin(phase));
                samples[index * 2 + 1] = static_cast<float>(gain * std::sin(phase + rightPhase));
            }
            meter.add(std::span(samples.data(), count * 2));
        }
    };
    const auto within = [](double value, double target, double tolerance) {
        return std::abs(value - target) <= tolerance;
    };

    LoudnessMeter calibration(rate, 2);
    if (!std::isnan(calibration.snapshot().truePeak))
        return false;
    tone(calibration, 1, -23);
    const auto first = calibration.snapshot();
    if (!within(first.momentary, -23, 0.1) || !std::isnan(first.shortTerm))
        return false;
    tone(calibration, 19, -23);
    const auto nominal = calibration.snapshot();
    if (!within(nominal.momentary, -23, 0.1) || !within(nominal.shortTerm, -23, 0.1)
        || !within(nominal.integrated, -23, 0.1) || !within(nominal.correlation, 1, 1e-8)
        || !within(nominal.range, 0, 0.1))
        return false;
    tone(calibration, 1, -23, std::numbers::pi);
    if (!within(calibration.snapshot().correlation, -1, 1e-8))
        return false;
    tone(calibration, 1, -23, std::numbers::pi / 2);
    if (!within(calibration.snapshot().correlation, 0, 1e-8))
        return false;

    LoudnessMeter range(rate, 2);
    tone(range, 20, -20);
    tone(range, 20, -30);
    if (!within(range.snapshot().range, 10, 1))
        return false;
    LoudnessMeter gated(rate, 2);
    tone(gated, 10, -36);
    tone(gated, 60, -23);
    tone(gated, 10, -36);
    if (!within(gated.snapshot().integrated, -23, 0.1))
        return false;

    LoudnessMeter intersample(rate, 2);
    std::vector<float> peakTone(rate * 2);
    for (int index = 0; index < rate; ++index) {
        const auto phase = std::numbers::pi * ((index % 4) / 2.0 + 0.25);
        const auto fade = std::min({1.0, index / 480.0, (rate - 1 - index) / 480.0});
        peakTone[index * 2] = peakTone[index * 2 + 1] = static_cast<float>(0.5 * fade * std::sin(phase));
    }
    intersample.add(peakTone);
    const auto peak = intersample.finish().truePeak;
    if (peak < -6.4 || peak > -5.8)
        return false;
    LoudnessMeter silence(rate, 1);
    const std::vector<float> silent(rate * 3);
    silence.add(silent);
    const auto silentReading = silence.finish();
    return silentReading.momentary == -std::numeric_limits<double>::infinity()
        && silentReading.truePeak == -std::numeric_limits<double>::infinity()
        && std::isnan(silentReading.correlation);
}

bool exerciseMonitorOutput(const QDir &root)
{
    const auto source = root.filePath(QStringLiteral("monitor-output.wav"));
    QByteArray pattern;
    for (int index = 0; index < 48; ++index) {
        const auto sample = littleEndian(static_cast<qint16>(8192 * std::sin(2 * std::numbers::pi * index / 48)));
        pattern += sample + sample;
    }
    if (!waveFile(source, 1, 16, pattern.repeated(800)))
        return false;

    somium::Playback playback(nullptr);
    playback.setLoudnessEnabled(true);
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(&playback, &somium::Playback::failed, &loop, &QEventLoop::quit);
    somium::LoudnessFrame frame;
    double completionPeak = 0;
    bool finished = false;
    QObject::connect(&playback, &somium::Playback::loudnessChanged, &loop,
                     [&](quint64 request, const somium::LoudnessFrame &reading) {
        if (request == playback.request())
            frame = reading;
    });
    QObject::connect(&playback, &somium::Playback::progress, &loop,
                     [&](quint64 request, qint64, float peak, bool) {
        if (request == playback.request())
            completionPeak = std::max(completionPeak, static_cast<double>(peak));
    });
    QObject::connect(&playback, &somium::Playback::ended, &loop, [&](quint64 request) {
        finished = request == playback.request();
        loop.quit();
    });
    const auto run = [&](somium::MonitorSettings settings) {
        finished = false;
        frame = {};
        completionPeak = 0;
        playback.setMonitorSettings(settings);
        playback.audition(source);
        timeout.start(5000);
        loop.exec();
        return finished;
    };
    if (!run({}) || completionPeak < 0.24 || std::abs(frame.correlation - 1) > 0.01)
        return false;
    const auto originalLoudness = frame.integrated;
    const auto originalPeak = frame.truePeak;
    if (!run({.dimLevel = somium::MonitorDim::Minus20, .dimEnabled = true}) || completionPeak > 0.026
        || !std::isfinite(frame.integrated) || !std::isfinite(originalLoudness)
        || !std::isfinite(frame.truePeak) || !std::isfinite(originalPeak)
        || std::abs(frame.integrated - originalLoudness + 20) > 0.15
        || std::abs(frame.truePeak - originalPeak + 20) > 0.15)
        return false;
    return run({.mode = somium::MonitorMode::Difference}) && completionPeak == 0
        && frame.truePeak == -std::numeric_limits<double>::infinity() && std::isnan(frame.correlation);
}

bool exerciseChannelRouting(const QDir &root, bool expectDirect)
{
    using namespace somium;
    const auto source = root.filePath(QStringLiteral("six-channel-transport.wav"));
    QByteArray pattern;
    for (int index = 0; index < 48; ++index) {
        const auto wave = std::sin(2 * std::numbers::pi * index / 48);
        for (int channel = 0; channel < 6; ++channel)
            pattern += littleEndian(static_cast<qint16>((channel + 1) * 2048 * wave));
    }
    if (!waveFile(source, 1, 16, pattern.repeated(700), {}, 6, 0x3f))
        return false;
    Playback playback(nullptr);
    playback.setLoudnessEnabled(true);
    playback.setLoop(true);
    playback.setMonitorSettings({.directOutput = true});
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(&playback, &Playback::failed, &loop, [&](quint64, const QString &error) {
        qCritical().noquote() << error;
        loop.quit();
    });
    int routedChannels = 0;
    QObject::connect(&playback, &Playback::outputRoutingChanged, &loop, [&](quint64 request, int channels) {
        if (request == playback.request())
            routedChannels = channels;
    });
    LoudnessFrame reading;
    bool received = false;
    QObject::connect(&playback, &Playback::loudnessChanged, &loop, [&](quint64 request, const LoudnessFrame &frame) {
        if (request == playback.request() && !std::isnan(frame.momentary)) {
            reading = frame;
            received = true;
            loop.quit();
        }
    });
    const auto measure = [&] {
        received = false;
        timeout.start(4000);
        loop.exec();
        return received;
    };
    playback.audition(source);
    if (!measure() || routedChannels != (expectDirect ? 6 : 2) || !std::isfinite(reading.momentary)) {
        qCritical("Unexpected initial routing to %d channels.", routedChannels);
        return false;
    }
    playback.setMonitorSettings({.directOutput = true, .soloChannel = 3});
    playback.seek(0);
    if (!measure() || std::abs(reading.truePeak - 20 * std::log10(0.25)) > 0.2)
        return false;
    if (expectDirect) {
        if (!std::isinf(reading.momentary) || !std::isnan(reading.correlation))
            return false;
    } else if (!std::isfinite(reading.momentary) || std::abs(reading.correlation - 1) > 0.01) {
        return false;
    }
    playback.setMonitorSettings({.mode = MonitorMode::Difference, .directOutput = true, .soloChannel = 3});
    playback.seek(0);
    if (!measure() || routedChannels != 2 || reading.truePeak != -std::numeric_limits<double>::infinity())
        return false;
    return true;
}

bool exercisePitchSpeed(const QDir &root)
{
    using namespace somium;
    constexpr int rate = 48000;
    constexpr int inputFrames = rate * 2;
    const auto point = [](int index) {
        return 0.25f * float(std::sin(2 * std::numbers::pi * (index % 120) / 120));
    };
    const auto peakFrequency = [&](std::span<const float> signal, int sampleRate, int channels) {
        const auto fft = analyzeSpectrum(signal, sampleRate, channels);
        const auto peak = std::max_element(fft.power.cbegin(), fft.power.cend());
        return std::distance(fft.power.cbegin(), peak) * fft.binHz();
    };
    for (const auto settings : {PitchSpeedSettings{12, 0, 100}, PitchSpeedSettings{0, 0, 175},
                                PitchSpeedSettings{-12, 50, 65}}) {
        PitchSpeedProcessor processor(rate, 2, settings);
        std::array<float, 734> block;
        int cursor = 0;
        int written = 0;
        std::vector<float> window;
        const auto source = [&](std::span<float> samples) {
            const auto count = std::min<int>({static_cast<int>(samples.size() / 2), 579, inputFrames - cursor});
            for (int index = 0; index < count; ++index) {
                samples[index * 2] = point(cursor + index);
                samples[index * 2 + 1] = 0;
            }
            cursor += count;
            return count;
        };
        for (;;) {
            const int count = processor.read(block, source);
            if (count < 0)
                return false;
            if (count == 0)
                break;
            if (written > rate / 4 && written < rate * 3 / 4)
                window.insert(window.end(), block.begin(), block.begin() + count * 2);
            written += count;
        }
        const auto frequency = 400 * std::exp2((settings.semitones + settings.cents / 100.0) / 12);
        if (pitchSpeedFrames(inputFrames, settings) != quint64(written)
            || window.size() < 512 || std::abs(peakFrequency(window, rate, 2) - frequency) > 8) {
            qCritical("Pitch/speed render produced %d frames at %.2f Hz.", written, peakFrequency(window, rate, 2));
            return false;
        }
    }
    const auto mono = root.filePath(QStringLiteral("pitch-source.wav"));
    QByteArray period;
    for (int index = 0; index < 120; ++index)
        period += littleEndian(static_cast<qint16>(point(index) * 32768));
    if (!waveFile(mono, 1, 16, period.repeated(inputFrames / 120), {}, 1))
        return false;
    const auto result = exportClips(mono, root, QStringLiteral("Pitched Export"), {{0, inputFrames - 1}},
                                    {.sampleRate = 44100}, {12, 0, 175});
    if (result.paths.size() != 1) {
        qCritical().noquote() << result.error;
        return false;
    }
    QString error;
    const auto decoder = openAudio(result.paths.first(), error);
    if (!decoder || decoder->stream().frames != 50400 || decoder->stream().rate != 44100) {
        qCritical("Pitched export has %lld frames at %d Hz.", decoder ? decoder->stream().frames : -1,
                  decoder ? decoder->stream().rate : -1);
        return false;
    }
    std::vector<float> rendered(8192);
    const auto read = decoder->read(8000, rendered);
    const auto frequency = peakFrequency(rendered, 44100, 1);
    if (read != qsizetype(rendered.size()) || std::abs(frequency - 800) > 8) {
        qCritical("Pitched export window has %d frames at %.2f Hz.", read, frequency);
        return false;
    }
    const auto tiny = exportClips(mono, root, QStringLiteral("Tiny Pitched Export"), {{30, 31}}, {}, {12, 0, 400});
    if (tiny.paths.size() != 1) {
        qCritical().noquote() << tiny.error;
        return false;
    }
    const auto tinyDecoder = openAudio(tiny.paths.first(), error);
    std::array<float, 1> onlySample{};
    return tinyDecoder && tinyDecoder->stream().frames == 1 && tinyDecoder->read(0, onlySample) == 1
        && std::abs(onlySample[0] - 0.25f) < 0.001f;
}

bool exerciseProcessedPlayback(const QDir &root)
{
    using namespace somium;
    const auto source = root.filePath(QStringLiteral("pitch-source.wav"));
    Playback playback(nullptr);
    playback.setSpectrumEnabled(true);
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(&playback, &Playback::failed, &loop, [&](quint64, const QString &error) {
        qCritical().noquote() << error;
        loop.quit();
    });
    bool ended = false;
    qint64 position = 0;
    double peakHz = 0;
    QElapsedTimer elapsed;
    qint64 quarter = -1;
    qint64 threeQuarters = -1;
    QObject::connect(&playback, &Playback::ended, &loop, [&](quint64 request) {
        ended = request == playback.request();
        loop.quit();
    });
    QObject::connect(&playback, &Playback::progress, &loop, [&](quint64 request, qint64 next, float, bool) {
        if (request == playback.request()) {
            position = next;
            if (quarter < 0 && position >= 500)
                quarter = elapsed.elapsed();
            if (threeQuarters < 0 && position >= 1500)
                threeQuarters = elapsed.elapsed();
        }
    });
    QObject::connect(&playback, &Playback::spectrumChanged, &loop, [&](quint64 request, const SpectrumFrame &frame) {
        if (request == playback.request() && !frame.power.isEmpty() && position > 200) {
            const auto peak = std::max_element(frame.power.cbegin(), frame.power.cend());
            peakHz = std::distance(frame.power.cbegin(), peak) * frame.binHz();
        }
    });
    elapsed.start();
    playback.audition(source, 0, true, PitchSpeedSettings{12, 0, 200});
    timer.start(5000);
    loop.exec();
    if (!ended || position != 2000 || quarter < 0 || threeQuarters - quarter < 300 || threeQuarters - quarter > 750
        || std::abs(peakHz - 800) > 10) {
        qCritical("Processed playback took %lld ms between source positions 0.5 and 1.5 s, at %.2f Hz, and ended at %lld ms.",
                  threeQuarters - quarter, peakHz, position);
        return false;
    }
    return true;
}

bool exerciseRecording(const QDir &root)
{
    using namespace somium;
    constexpr int frames = 12517;
    const auto sample = [](int index) { return index % 257 == 0 ? 1.0f : float((index % 255) - 127) / 128.0f; };
    auto run = [&](RecordingFormat format, int channels, quint32 mask) {
        const auto targetName = QStringLiteral("录音 %1").arg(channels);
        const auto extension = format == RecordingFormat::Wave ? QStringLiteral(".wav") : QStringLiteral(".flac");
        const auto collision = root.filePath(targetName + extension);
        QFile original(collision);
        if (!original.open(QIODevice::WriteOnly) || original.write("keep") != 4)
            return false;
        original.close();
        std::promise<std::pair<QString, QString>> complete;
        auto result = complete.get_future();
        {
            PlaybackRecording recording({root.absolutePath(), targetName, format}, {0, 48000, channels, 0, mask},
                [&complete](QString path, QString error) { complete.set_value({std::move(path), std::move(error)}); });
            std::vector<float> block;
            for (int start = 0; start < frames; start += 691) {
                const auto count = std::min(691, frames - start);
                block.resize(count * channels);
                for (int index = 0; index < count * channels; ++index)
                    block[index] = sample(start * channels + index);
                if (!recording.append(block))
                    return false;
            }
        }
        const auto [path, error] = result.get();
        if (path != root.filePath(targetName + QStringLiteral(" (2)") + extension) || !error.isEmpty()) {
            qCritical().noquote() << "Recording publication failed:" << path << error;
            return false;
        }
        QString decodeError;
        const auto decoder = openAudio(path, decodeError);
        const auto bits = format == RecordingFormat::Wave ? 32 : 24;
        if (!decoder || decoder->stream().frames != frames || decoder->stream().bits != bits)
            return false;
        std::vector<float> block(667 * channels);
        for (int start = 0; start < frames;) {
            const auto read = decoder->read(start, block);
            if (read <= 0)
                return false;
            for (int index = 0; index < read * channels; ++index) {
                const auto input = sample(start * channels + index);
                const auto expected = bits == 24 && input == 1.0f ? 1.0f - 1.0f / 8388608 : input;
                if (block[index] != expected)
                    return false;
            }
            start += read;
        }
        return original.open(QIODevice::ReadOnly) && original.readAll() == "keep";
    };
    if (!run(RecordingFormat::Wave, 2, 0) || !run(RecordingFormat::Flac, 6, 0x3f))
        return false;

    std::promise<std::pair<QString, QString>> complete;
    auto result = complete.get_future();
    {
        PlaybackRecording empty({root.absolutePath(), QStringLiteral("Empty"), RecordingFormat::Wave},
                                {0, 48000, 2}, [&complete](QString path, QString error) {
            complete.set_value({std::move(path), std::move(error)});
        });
    }
    const auto [path, error] = result.get();
    if (!path.isEmpty() || error.isEmpty())
        return false;

    std::promise<std::pair<QString, QString>> overrun;
    auto overrunResult = overrun.get_future();
    {
        PlaybackRecording interrupted({root.absolutePath(), QStringLiteral("Interrupted"), RecordingFormat::Wave},
                                      {0, 48000, 1}, [&overrun](QString output, QString problem) {
            overrun.set_value({std::move(output), std::move(problem)});
        });
        const std::vector<float> accepted(512, 0.125f);
        const std::vector<float> excessive(48001, 0.25f);
        if (!interrupted.append(accepted) || interrupted.append(excessive))
            return false;
    }
    const auto [partial, warning] = overrunResult.get();
    QString decodeError;
    const auto decoder = openAudio(partial, decodeError);
    return decoder && decoder->stream().frames == 512 && !warning.isEmpty()
        && root.entryList({QStringLiteral(".somium-recording-*")}, QDir::Files | QDir::Hidden).isEmpty();
}

bool exerciseRenderedRecording(const QDir &root)
{
    using namespace somium;
    const auto source = root.filePath(QStringLiteral("recording-source.wav"));
    QByteArray period;
    for (int index = 0; index < 120; ++index) {
        const auto sample = littleEndian(static_cast<qint16>(16384 * std::sin(2 * std::numbers::pi * index / 120)));
        period += sample + sample;
    }
    if (!waveFile(source, 1, 16, period.repeated(1000)))
        return false;
    const auto original = digest(source);

    Playback playback(nullptr);
    playback.setLoopRegion(0, 100);
    playback.setMonitorSettings({.mode = MonitorMode::Difference, .dimLevel = MonitorDim::Minus20,
                                 .invertRight = true, .dimEnabled = true});
    QEventLoop loop;
    QString destination;
    QString error;
    bool started = false;
    bool finishing = false;
    bool recordingRequested = false;
    bool paused = false;
    bool stopRequested = false;
    QObject::connect(&playback, &Playback::started, &loop, [&](quint64 request) {
        if (request == playback.request())
            started = true;
    });
    qint64 advanced = 0;
    qint64 lastPosition = 0;
    QObject::connect(&playback, &Playback::progress, &loop, [&](quint64 request, qint64 position, float peak, bool) {
        if (request != playback.request() || stopRequested || peak <= 0)
            return;
        if (!recordingRequested) {
            if (position < 10)
                return;
            recordingRequested = true;
            lastPosition = position;
            playback.startRecording({root.absolutePath(), QStringLiteral("Rendered Loop"), RecordingFormat::Flac});
            return;
        }
        advanced += (position - lastPosition + 100) % 100;
        lastPosition = position;
        if (!paused && advanced >= 220) {
            paused = true;
            playback.setPaused(true);
            QTimer::singleShot(250, &loop, [&] { playback.setPaused(false); });
        } else if (paused && advanced >= 700) {
            stopRequested = true;
            playback.stop();
        }
    });
    QObject::connect(&playback, &Playback::recordingFinishing, &loop, [&] { finishing = true; });
    QObject::connect(&playback, &Playback::recordingFinished, &loop, [&](const QString &path, const QString &problem) {
        destination = path;
        error = problem;
        loop.quit();
    });
    QObject::connect(&playback, &Playback::failed, &loop, [&](quint64, const QString &problem) {
        error = problem;
        loop.quit();
    });
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    playback.audition(source, 0, true, PitchSpeedSettings{12, 0, 175});
    loop.exec();
    if (!started || !paused || !finishing || destination.isEmpty() || !error.isEmpty()) {
        qCritical().noquote() << "Playback recording did not finish:" << error;
        return false;
    }
    const auto decoder = openAudio(destination, error);
    if (!decoder || decoder->stream().channels != 2 || decoder->stream().frames < decoder->stream().rate / 5) {
        qCritical().noquote() << "Captured unexpected stream" << (decoder ? decoder->stream().channels : 0)
                              << (decoder ? decoder->stream().frames : 0) << error;
        return false;
    }
    const auto stream = decoder->stream();
    std::vector<float> samples(8192 * stream.channels);
    const auto count = decoder->read(stream.frames / 3, samples);
    if (count <= 0) {
        qCritical("Could not decode the recorded loop.");
        return false;
    }
    const auto contents = std::span(samples).first(count * stream.channels);
    const auto analysis = analyzeSpectrum(contents, stream.rate, stream.channels);
    const auto peakBin = std::max_element(analysis.power.cbegin(), analysis.power.cend()) - analysis.power.cbegin();
    double energy = 0;
    for (int frame = 0; frame < count; ++frame) {
        if (samples[frame * 2] != samples[frame * 2 + 1]) {
            qCritical("The difference monitor was not duplicated across the recorded channels.");
            return false;
        }
        const auto sample = samples[frame * 2];
        energy += sample * sample;
    }
    const auto rms = std::sqrt(energy / count);
    if (std::abs(peakBin * analysis.binHz() - 800) > 12 || rms < 0.02 || rms > 0.045) {
        qCritical("Playback recording peak was %.2f Hz with %.4f RMS.", peakBin * analysis.binHz(), rms);
        return false;
    }
    return !original.isEmpty() && original == digest(source);
}

bool exerciseRf64Recording(const QDir &root)
{
    using namespace somium;
    const auto factory = reinterpret_cast<OpenRecordingEncoder>(resolveMediaSymbol("somium_open_recording_encoder"));
    if (!factory)
        return false;
    const auto path = root.filePath(QStringLiteral("rf64-recording.wav"));
    QFile output(path);
    if (!output.open(QIODevice::ReadWrite))
        return false;
    constexpr int channels = 8;
    constexpr int rate = 48000;
    constexpr quint32 speakerMask = 0x63f;
    constexpr qint64 frames = (qint64{1} << 32) / (channels * sizeof(float)) + 17;
    QString error;
    std::unique_ptr<RecordingEncoder> encoder(factory(output, {0, rate, channels, 0, speakerMask},
                                                       RecordingFormat::Wave, error));
    if (!encoder)
        return false;
    std::vector<float> block(16384 * channels);
    block[3] = -0.5f;
    for (qint64 offset = 0; offset < frames; offset += block.size() / channels) {
        const auto count = qMin<qint64>(block.size() / channels, frames - offset);
        if (!encoder->append(std::span<const float>(block).first(count * channels), error)) {
            qCritical().noquote() << error;
            return false;
        }
    }
    if (!encoder->finalize(error)) {
        qCritical().noquote() << error;
        return false;
    }
    encoder.reset();
    if (!output.flush() || !output.seek(0) || output.read(4) != "RF64")
        return false;
    output.close();
    const auto decoder = openAudio(path, error);
    if (!decoder)
        return false;
    const auto stream = decoder->stream();
    std::array<float, channels> sample;
    return stream.frames == frames && stream.speakerMask == speakerMask && stream.bits == 32
        && decoder->read(frames - 17, sample) == 1 && sample[3] == -0.5f
        && decoder->read(frames - 1, sample) == 1 && sample[3] == 0;
}

bool exerciseSpectrum()
{
    using namespace somium;
    const auto a4 = noteFrequency(69);
    if (a4 != 440 || noteFrequency(81) != 880 || noteFrequency(57) != 220)
        return false;
    for (const int rate : {32000, 44100, 48000, 96000, 192000}) {
        const int size = spectrumWindowSize(rate);
        const auto toneBin = qRound(a4 * size / rate);
        std::vector<float> samples(size * 2);
        for (int sample = 0; sample < size; ++sample) {
            const auto phase = 2 * std::numbers::pi * (double(sample) / size) * toneBin;
            samples[sample * 2] = 0.5f * float(std::sin(phase));
            samples[sample * 2 + 1] = -samples[sample * 2];
        }
        const auto spectrum = analyzeSpectrum(samples, rate, 2);
        if (spectrum.fftSize != size || spectrum.sampleRate != rate || spectrum.power.size() != size / 2 + 1)
            return false;
        const auto peak = std::max_element(spectrum.power.cbegin(), spectrum.power.cend());
        const auto frequency = std::distance(spectrum.power.cbegin(), peak) * spectrum.binHz();
        if (std::abs(frequency - a4) > spectrum.binHz() / 2 || std::abs(*peak - 0.25f) > 0.001f
            || std::abs(spectrum.peakPower(430, 450) - 0.25f) > 0.001f || spectrum.peakPower(1000, 1020) > 1e-7f
            || spectrum.peakPower(rate, rate + 100) != 0 || spectrum.peakPower(450, 430) != 0)
            return false;
    }
    return true;
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication application(argc, argv);
    QTemporaryDir directory;
    QString source;
    const QDir root(directory.path());
    const auto arguments = application.arguments();
#ifdef Q_OS_LINUX
    if (arguments.contains(QStringLiteral("--alsa-output"))) {
        if (directory.isValid() && exerciseAlsaOutput(root))
            return 0;
        qCritical("Direct ALSA output or captured PCM verification failed.");
        return 1;
    }
#elif defined(Q_OS_WIN)
    const auto windowsOutput = arguments.indexOf(QStringLiteral("--windows-output"));
    if (windowsOutput >= 0) {
        const auto name = arguments.value(windowsOutput + 1);
        const auto passed = [&](somium::AudioBackend backend, const QString &label) {
            return directory.isValid() && exerciseWindowsOutput(root, backend, label);
        };
        using somium::AudioBackend;
        const auto outputs = std::array{
            std::tuple{"wasapi-shared", AudioBackend::WasapiShared, "WASAPI shared"},
            std::tuple{"wasapi-exclusive", AudioBackend::WasapiExclusive, "WASAPI exclusive"},
            std::tuple{"directsound", AudioBackend::DirectSound, "DirectSound"},
            std::tuple{"asio", AudioBackend::Asio, "ASIO"},
        };
        for (const auto &[option, backend, label] : outputs) {
            if (name == QLatin1StringView(option) && passed(backend, QString::fromLatin1(label)))
                return 0;
        }
        qCritical("Windows output fixture failed. Specify wasapi-shared, wasapi-exclusive, directsound, or asio and provide an available endpoint.");
        return 1;
    }
#endif
    const int outputDevices = arguments.indexOf(QStringLiteral("--output-devices"));
    if (outputDevices >= 0) {
        if (outputDevices + 1 >= arguments.size()
            || !exerciseOutputDevices(arguments.at(outputDevices + 1))) {
            qCritical("Output device listing failed. Specify qt, pipewire, alsa, jack, wasapi-shared, wasapi-exclusive, directsound, or asio.");
            return 1;
        }
        return 0;
    }
    const int apeTracker = arguments.indexOf(QStringLiteral("--ape-tracker"));
    if (apeTracker >= 0) {
        if (!directory.isValid() || apeTracker + 1 >= arguments.size()
            || !exerciseApe(root, arguments.at(apeTracker + 1)) || !exerciseTrackers(root)) {
            qCritical("APE or tracker decoding, metadata, seeking, or waveform verification failed.");
            return 1;
        }
        return 0;
    }
    if (!directory.isValid() || !exerciseDecoder(root) || !exercisePeaks(root, source) || !exerciseSpectrum()) {
        qCritical("PCM decoding, waveform cache, or spectrum verification failed.");
        return 1;
    }
    if (!exerciseMidi(root)) {
        qCritical("MIDI timing, markers, SoundFont rendering, or extraction verification failed.");
        return 1;
    }
    if (!exerciseClipExport(root)) {
        qCritical("Clip export fixture failed.");
        return 1;
    }
    if (!exerciseClipPreset(root)) {
        qCritical("Clip preset conversion or metadata verification failed.");
        return 1;
    }
    if (!exerciseSnapping(root)) {
        qCritical("Waveform snapping fixture failed.");
        return 1;
    }
    if (!exerciseMonitoring()) {
        qCritical("Playback monitoring fixture failed.");
        return 1;
    }
    if (!exerciseLoudness()) {
        qCritical("EBU loudness calibration, true peak, range, or correlation fixture failed.");
        return 1;
    }
    if (!exercisePitchSpeed(root)) {
        qCritical("Pitch, playback speed, or processed clip export fixture failed.");
        return 1;
    }
    if (!exerciseRecording(root)) {
        qCritical("Rendered audio recording fixture failed.");
        return 1;
    }
    const int media = arguments.indexOf(QStringLiteral("--media"));
    QString mediaSource;
    if (media >= 0 && (media + 1 >= arguments.size()
        || !exerciseMedia(root, arguments.at(media + 1), mediaSource)
        || !exerciseAdditionalFormats(root, arguments.at(media + 1))
        || !exerciseDsdFormats(root, arguments.at(media + 1)))) {
        qCritical("Media format verification failed.");
        return 1;
    }
    const bool output = arguments.contains(QStringLiteral("--output"));
    if ((output || arguments.contains(QStringLiteral("--trigger-output"))) && !exerciseTriggeredSlice(source)) {
        qCritical("One-shot triggered slice fixture failed.");
        return 1;
    }
    if (output && (!exercisePlayback(source) || (!mediaSource.isEmpty() && !exercisePlayback(mediaSource))
                  || !exerciseMonitorOutput(root) || !exerciseChannelRouting(root, false) || !exerciseProcessedPlayback(root))) {
        qCritical("Audio output verification failed.");
        return 1;
    }
    if ((output || arguments.contains(QStringLiteral("--record-output"))) && !exerciseRenderedRecording(root)) {
        qCritical("Rendered playback capture verification failed.");
        return 1;
    }
    if (arguments.contains(QStringLiteral("--multichannel-output")) && !exerciseChannelRouting(root, true)) {
        qCritical("Direct multichannel output verification failed.");
        return 1;
    }
    if (arguments.contains(QStringLiteral("--record-rf64")) && !exerciseRf64Recording(root)) {
        qCritical("RF64 recording verification failed.");
        return 1;
    }
    return 0;
}
