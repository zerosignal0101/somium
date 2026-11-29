#include "audio/decoder.h"

#include "audio/midifile.h"
#include "metadata/wavemetadata.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLibrary>
#include <QMutex>
#include <QtEndian>

#include <bit>
#include <cmath>
#include <limits>

namespace somium {
namespace {

QMutex soundFontMutex;
QString configuredSoundFont;

QFunctionPointer resolveModuleSymbol(const QString &name, const char *symbol)
{
    QLibrary module(QDir(QCoreApplication::applicationDirPath()).filePath(name));
    module.setLoadHints(QLibrary::PreventUnloadHint);
    return module.resolve(symbol);
}

template <class Integer>
Integer integerAt(const char *bytes, bool bigEndian)
{
    return bigEndian ? qFromBigEndian<Integer>(bytes) : qFromLittleEndian<Integer>(bytes);
}

class WaveDecoder final : public AudioDecoder
{
public:
    explicit WaveDecoder(const QString &path)
        : file_(path)
    {
    }

    bool open(QString &error)
    {
        if (!file_.open(QIODevice::ReadOnly)) {
            error = file_.errorString();
            return false;
        }
        layout_ = readWavePcmLayout(file_);
        const auto bits = layout_.containerBits;
        const bool supported = layout_.format == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32);
        const bool floating = layout_.format == 3 && (bits == 32 || bits == 64);
        if ((!supported && !floating) || layout_.channels < 1 || layout_.channels > 64
            || layout_.sampleRate < 1000 || layout_.sampleRate > 768000
            || layout_.blockAlign != layout_.channels * (bits / 8)
            || layout_.dataOffset < 0 || layout_.dataBytes < layout_.blockAlign) {
            error = QCoreApplication::translate("AudioDecoder", "This file is not a supported PCM or float WAV.");
            return false;
        }
        return true;
    }

    AudioStream stream() const override
    {
        return {layout_.dataBytes / layout_.blockAlign, static_cast<int>(layout_.sampleRate),
                layout_.channels, layout_.validBits, layout_.channelMask};
    }

    bool supportsSparsePreview() const override { return true; }

    int read(qint64 firstFrame, std::span<float> interleaved) override
    {
        const auto info = stream();
        if (firstFrame < 0 || firstFrame >= info.frames)
            return 0;
        const auto left = info.frames - firstFrame;
        const auto capacity = static_cast<qint64>(interleaved.size() / info.channels);
        const auto count = qMin(qMin(left, capacity), qint64(8192));
        if (count == 0)
            return 0;
        const auto offset = layout_.dataOffset + firstFrame * layout_.blockAlign;
        if (file_.pos() != offset && !file_.seek(offset))
            return -1;
        input_.resize(count * layout_.blockAlign);
        const auto bytes = file_.read(input_.data(), input_.size());
        if (bytes != input_.size())
            return -1;

        const auto sampleBytes = layout_.containerBits / 8;
        for (qint64 sample = 0; sample < count * info.channels; ++sample)
            interleaved[sample] = sampleValue(input_.constData() + sample * sampleBytes);
        return static_cast<int>(count);
    }

private:
    float sampleValue(const char *bytes) const
    {
        const auto bits = layout_.containerBits;
        if (layout_.format == 3) {
            const auto value = bits == 32
                ? std::bit_cast<float>(integerAt<quint32>(bytes, layout_.bigEndian))
                : std::bit_cast<double>(integerAt<quint64>(bytes, layout_.bigEndian));
            constexpr double limit = std::numeric_limits<float>::max();
            return std::isfinite(value) ? static_cast<float>(qBound(-limit, value, limit)) : 0;
        }
        if (bits == 8)
            return (static_cast<unsigned char>(*bytes) - 128) / 128.0f;
        if (bits == 16)
            return integerAt<qint16>(bytes, layout_.bigEndian) / 32768.0f;
        if (bits == 32)
            return static_cast<float>(integerAt<qint32>(bytes, layout_.bigEndian) / 2147483648.0);

        const auto *raw = reinterpret_cast<const unsigned char *>(bytes);
        const quint32 packed = layout_.bigEndian ? (raw[0] << 16) | (raw[1] << 8) | raw[2]
                                                 : (raw[2] << 16) | (raw[1] << 8) | raw[0];
        const auto value = std::bit_cast<qint32>(packed << 8);
        return static_cast<float>(value / 2147483648.0);
    }

    QFile file_;
    WavePcmLayout layout_;
    QByteArray input_;
};

} // namespace

qint64 AudioStream::durationMs() const
{
    if (rate <= 0 || frames <= 0)
        return 0;
    if (frames / rate > (std::numeric_limits<qint64>::max() - 999) / 1000)
        return std::numeric_limits<qint64>::max();
    return frames / rate * 1000 + frames % rate * 1000 / rate;
}

QFunctionPointer resolveMediaSymbol(const char *symbol)
{
    return resolveModuleSymbol(QStringLiteral("somium_media"), symbol);
}

QString midiSoundFontPath()
{
    {
        const QMutexLocker lock(&soundFontMutex);
        if (!configuredSoundFont.isEmpty())
            return configuredSoundFont;
    }
    const auto nearby = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("default-GM.sf2"));
    if (QFileInfo(nearby).isFile())
        return nearby;
#ifdef Q_OS_LINUX
    const auto installed = QStringLiteral("/usr/share/sounds/sf2/default-GM.sf2");
    if (QFileInfo(installed).isFile())
        return installed;
#endif
    return {};
}

void setMidiSoundFontPath(const QString &path)
{
    const QMutexLocker lock(&soundFontMutex);
    configuredSoundFont = path;
}

QByteArray midiSoundFontRevision()
{
    const QFileInfo bank(midiSoundFontPath());
    QByteArray identity;
    QDataStream stream(&identity, QIODevice::WriteOnly);
    stream.setVersion(QDataStream::Qt_6_0);
    stream << bank.filePath() << bank.size() << bank.lastModified().toMSecsSinceEpoch()
           << bank.metadataChangeTime().toMSecsSinceEpoch() << bank.canonicalFilePath()
           << midiRenderFormatRevision;
    return QCryptographicHash::hash(identity, QCryptographicHash::Sha256).toHex();
}

std::unique_ptr<AudioDecoder> openAudio(const QString &path, QString &error)
{
    if (isMidiPath(path)) {
        const auto bank = midiSoundFontPath();
        if (bank.isEmpty()) {
            error = QCoreApplication::translate("AudioDecoder", "Choose a SoundFont (.sf2) on the Playback tab in Preferences to audition MIDI.");
            return {};
        }
        const QFileInfo soundFont(bank);
        if (!soundFont.isFile() || !soundFont.isReadable()) {
            error = QCoreApplication::translate("AudioDecoder", "Could not read the SoundFont %1. Check the path on the Playback tab in Preferences.")
                .arg(QDir::toNativeSeparators(bank));
            return {};
        }
        using OpenMidiDecoder = AudioDecoder *(*)(const QString &, const QString &, QString &);
        static const auto factory = reinterpret_cast<OpenMidiDecoder>(
            resolveModuleSymbol(QStringLiteral("somium_midi"), "somium_open_midi"));
        if (!factory) {
            error = QCoreApplication::translate("AudioDecoder", "Could not load the MIDI renderer.");
            return {};
        }
        error.clear();
        return std::unique_ptr<AudioDecoder>(factory(path, bank, error));
    }
    if (isWavePath(path)) {
        if (auto wave = openWaveAudio(path, error))
            return wave;
    }

    static const auto factory = reinterpret_cast<OpenMediaDecoder>(resolveMediaSymbol("somium_open_media"));
    if (!factory) {
        if (error.isEmpty())
            error = QCoreApplication::translate("AudioDecoder", "Could not load the media decoder.");
        return {};
    }
    error.clear();
    return std::unique_ptr<AudioDecoder>(factory(path, error));
}

std::unique_ptr<AudioDecoder> openWaveAudio(const QString &path, QString &error)
{
    auto wave = std::make_unique<WaveDecoder>(path);
    if (!wave->open(error))
        return {};
    error.clear();
    return wave;
}

} // namespace somium
