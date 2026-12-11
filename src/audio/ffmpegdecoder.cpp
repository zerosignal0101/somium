#include "audio/decoder.h"

#include "metadata/filemetadata.h"
#include "metadata/tagencoding.h"

#include <QCoreApplication>
#include <QFile>
#include <QtEndian>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avstring.h>
#include <libavutil/channel_layout.h>
#include <libavutil/mathematics.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <cmath>
#include <limits>
#include <vector>

namespace somium {
namespace {

int readBytes(void *opaque, uint8_t *buffer, int size)
{
    const auto count = static_cast<QFile *>(opaque)->read(reinterpret_cast<char *>(buffer), size);
    return count > 0 ? static_cast<int>(count) : count == 0 ? AVERROR_EOF : AVERROR(EIO);
}

int64_t seekBytes(void *opaque, int64_t offset, int mode)
{
    auto &file = *static_cast<QFile *>(opaque);
    const auto size = file.size();
    mode &= ~AVSEEK_FORCE;
    if (mode == AVSEEK_SIZE)
        return size;
    qint64 base = 0;
    switch (mode) {
    case SEEK_SET: break;
    case SEEK_CUR: base = file.pos(); break;
    case SEEK_END: base = size; break;
    default: return AVERROR(EINVAL);
    }
    if (offset < -base || offset > size - base)
        return AVERROR(EINVAL);
    const auto position = base + offset;
    return file.seek(position) ? position : AVERROR(EIO);
}

int denyExternalInput(AVFormatContext *, AVIOContext **, const char *, int, AVDictionary **)
{
    return AVERROR(EACCES);
}

QString describeError(int result)
{
    switch (result) {
    case AVERROR_STREAM_NOT_FOUND:
        return QCoreApplication::translate("AudioDecoder", "This file has no audio track.");
    case AVERROR_DEMUXER_NOT_FOUND:
        return QCoreApplication::translate("AudioDecoder", "This file's container format is not supported.");
    case AVERROR_DECODER_NOT_FOUND:
        return QCoreApplication::translate("AudioDecoder", "This file's audio codec is not supported.");
    default:
        break;
    }
    char detail[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(result, detail, sizeof(detail));
    return QCoreApplication::translate("AudioDecoder", "Could not decode this audio file. %1")
        .arg(QString::fromUtf8(detail));
}

int bitsPerSample(const AVCodecParameters &parameters)
{
    switch (parameters.codec_id) {
    case AV_CODEC_ID_DSD_LSBF:
    case AV_CODEC_ID_DSD_MSBF:
    case AV_CODEC_ID_DSD_LSBF_PLANAR:
    case AV_CODEC_ID_DSD_MSBF_PLANAR:
    case AV_CODEC_ID_DST:
        return 1;
    default:
        break;
    }
    return parameters.bits_per_raw_sample > 0 ? parameters.bits_per_raw_sample
                                              : av_get_exact_bits_per_sample(parameters.codec_id);
}

qint64 dsfFrames(QFile &file, const AVCodecParameters &parameters)
{
    const auto position = file.pos();
    if (!file.seek(64))
        return 0;
    const auto header = file.read(28);
    const auto restored = file.seek(position);
    if (!restored || header.size() != 28 || QByteArrayView(header).sliced(16, 4) != "data")
        return 0;
    const auto channels = parameters.ch_layout.nb_channels;
    const auto frames = qFromLittleEndian<quint64>(header.constData()) / 8;
    const auto block = qFromLittleEndian<quint32>(header.constData() + 8);
    const auto chunkSize = qFromLittleEndian<quint64>(header.constData() + 20);
    if (channels <= 0 || frames == 0 || block == 0 || chunkSize < 12 || chunkSize > quint64(file.size() - 80))
        return 0;
    const auto blocks = (frames - 1) / block + 1;
    const auto channelBytes = (chunkSize - 12) / channels;
    return blocks <= channelBytes / block && frames <= quint64(std::numeric_limits<qint64>::max() / 2)
        ? static_cast<qint64>(frames) : 0;
}

class MediaInput
{
public:
    explicit MediaInput(const QString &path) : file_(path) {}

    ~MediaInput()
    {
        av_packet_free(&packet_);
        av_frame_free(&frame);
        avcodec_free_context(&codec);
        avformat_close_input(&format);
        if (io_) {
            av_freep(&io_->buffer);
            avio_context_free(&io_);
        }
    }

    int probe()
    {
        if (!file_.open(QIODevice::ReadOnly))
            return AVERROR(EIO);
        constexpr int ioSize = 32 * 1024;
        auto *bytes = static_cast<uint8_t *>(av_malloc(ioSize));
        if (!bytes)
            return AVERROR(ENOMEM);
        io_ = avio_alloc_context(bytes, ioSize, 0, &file_, readBytes, nullptr, seekBytes);
        if (!io_) {
            av_free(bytes);
            return AVERROR(ENOMEM);
        }
        format = avformat_alloc_context();
        if (!format)
            return AVERROR(ENOMEM);
        format->pb = io_;
        format->flags |= AVFMT_FLAG_CUSTOM_IO;
        format->io_open = denyExternalInput;
        const int result = avformat_open_input(&format, "", nullptr, nullptr);
        if (result < 0)
            return result;
        if (!isContainer("mov") && !isContainer("matroska")
            && !av_match_name(format->iformat->name, "wav,flac,mp3,ogg,aac,aiff,wv,ape,tta,asf,dsf,iff,libopenmpt"))
            return AVERROR_DEMUXER_NOT_FOUND;
        if (const int probe = avformat_find_stream_info(format, nullptr); probe < 0)
            return probe;
        const int index = av_find_best_stream(format, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
        if (index < 0)
            return index;
        stream = format->streams[index];
        if (isContainer("dsf")) {
            declaredFrames = dsfFrames(file_, *stream->codecpar);
            if (declaredFrames <= 0)
                return AVERROR_INVALIDDATA;
        } else if (isContainer("ape") && stream->duration > 0 && stream->codecpar->sample_rate > 0) {
            declaredFrames = av_rescale_q(stream->duration, stream->time_base, {1, stream->codecpar->sample_rate});
        }
        return 0;
    }

    int open()
    {
        if (const int result = probe(); result < 0)
            return result;
        const AVCodec *decoder = avcodec_find_decoder(stream->codecpar->codec_id);
        if (!decoder)
            return AVERROR_DECODER_NOT_FOUND;
        codec = avcodec_alloc_context3(decoder);
        frame = av_frame_alloc();
        packet_ = av_packet_alloc();
        if (!codec || !frame || !packet_)
            return AVERROR(ENOMEM);
        if (const int parameters = avcodec_parameters_to_context(codec, stream->codecpar); parameters < 0)
            return parameters;
        codec->pkt_timebase = stream->time_base;
        codec->thread_count = 1;
        return avcodec_open2(codec, decoder, nullptr);
    }

    int nextFrame()
    {
        av_frame_unref(frame);
        for (;;) {
            const int received = avcodec_receive_frame(codec, frame);
            if (received != AVERROR(EAGAIN))
                return received;
            if (draining_)
                return AVERROR_INVALIDDATA;
            int read;
            do {
                av_packet_unref(packet_);
                read = av_read_frame(format, packet_);
            } while (read >= 0 && packet_->stream_index != stream->index);
            if (read < 0 && read != AVERROR_EOF)
                return read;
            draining_ = read == AVERROR_EOF;
            const int sent = avcodec_send_packet(codec, draining_ ? nullptr : packet_);
            av_packet_unref(packet_);
            if (sent < 0)
                return sent;
        }
    }

    bool seek(qint64 timestamp)
    {
        if (av_seek_frame(format, stream->index, timestamp, AVSEEK_FLAG_BACKWARD) < 0)
            return false;
        avcodec_flush_buffers(codec);
        av_frame_unref(frame);
        draining_ = false;
        return true;
    }

    bool isContainer(const char *name) const { return av_match_name(name, format->iformat->name); }

    qint64 durationIn(AVRational unit) const
    {
        if (declaredFrames > 0 && stream->codecpar->sample_rate > 0)
            return av_rescale_q_rnd(declaredFrames, {1, stream->codecpar->sample_rate}, unit, AV_ROUND_DOWN);
        if (stream->duration <= 0)
            return av_rescale_q(format->duration, AV_TIME_BASE_Q, unit);
        const auto duration = av_rescale_q(stream->duration, stream->time_base, unit);
        const auto &parameters = *stream->codecpar;
        if (parameters.codec_id != AV_CODEC_ID_OPUS || !isContainer("ogg") || parameters.sample_rate <= 0)
            return duration;
        return duration - av_rescale_q(parameters.initial_padding, {1, parameters.sample_rate}, unit);
    }

    AVFormatContext *format = nullptr;
    AVCodecContext *codec = nullptr;
    AVStream *stream = nullptr;
    AVFrame *frame = nullptr;
    qint64 declaredFrames = 0;

private:
    QFile file_;
    AVIOContext *io_ = nullptr;
    AVPacket *packet_ = nullptr;
    bool draining_ = false;
};

class MediaDecoder final : public AudioDecoder
{
public:
    explicit MediaDecoder(const QString &path) : path_(path) {}

    ~MediaDecoder() override
    {
        swr_free(&conversion_);
        av_channel_layout_uninit(&layout_);
    }

    int open()
    {
        if (const int result = restart(); result < 0)
            return result;
        const auto &codec = *input_->codec;
        const auto &stream = *input_->stream;
        if (codec.sample_rate < 1000 || codec.sample_rate > 768000
            || codec.ch_layout.nb_channels < 1 || codec.ch_layout.nb_channels > 64)
            return AVERROR_INVALIDDATA;

        info_.rate = codec.sample_rate;
        info_.channels = codec.ch_layout.nb_channels;
        info_.bits = bitsPerSample(*stream.codecpar);
        if (codec.ch_layout.order == AV_CHANNEL_ORDER_NATIVE
            && codec.ch_layout.u.mask <= std::numeric_limits<quint32>::max())
            info_.speakerMask = static_cast<quint32>(codec.ch_layout.u.mask);

        info_.frames = input_->durationIn({1, info_.rate});
        const auto *container = input_->format->iformat->name;
        const auto exactDuration = input_->isContainer("mov") || av_match_name(container, "wav,flac,ogg,aiff,wv,ape");
        // These demuxers seek by timestamp, so a jump can land near the target
        // instead of decoding from the last read position. Raw ADTS stays
        // sequential: its bitrate-estimated index makes the last frame after a
        // seek decode differently. Tracker modules render faster than they play.
        fastSeek_ = exactDuration || input_->isContainer("matroska")
            || av_match_name(container, "mp3,tta,asf,dsf,iff");
        info_.exactFrames = input_->declaredFrames > 0 || (stream.duration > 0 && exactDuration);
        if (info_.frames <= 0 || info_.frames > std::numeric_limits<qint64>::max() / 2)
            return AVERROR_INVALIDDATA;
        return 0;
    }

    AudioStream stream() const override { return info_; }
    int read(qint64 firstFrame, std::span<float> interleaved) override
    {
        const auto capacity = qMin<qint64>(8192, interleaved.size() / info_.channels);
        if (capacity == 0 || firstFrame < 0 || (info_.exactFrames && firstFrame >= info_.frames))
            return 0;
        if (!originKnown_) {
            const int initial = loadFrame();
            if (initial <= 0)
                return initial;
        }
        const bool farAhead = firstFrame - decodedEnd_ >= qint64(info_.rate) * 2;
        if (firstFrame < frameStart_ || (fastSeek_ && farAhead)) {
            if (seekNear(firstFrame)) {
                const int next = loadFrame();
                if (next <= 0 || frameStart_ > firstFrame) {
                    if (restart() < 0)
                        return -1;
                }
            } else if (restart() < 0) {
                return -1;
            }
        }

        int written = 0;
        while (written < capacity && (!info_.exactFrames || firstFrame < info_.frames)) {
            if (firstFrame >= decodedEnd_) {
                const int next = loadFrame();
                if (next < 0) {
                    // Some files end with a truncated packet that makes the
                    // decoder fail after part of the last chunk was decoded.
                    // Keep those samples and let the next read report the end
                    // of the stream instead of failing the whole playback.
                    if (written > 0)
                        break;
                    return -1;
                }
                if (next == 0)
                    break;
                continue;
            }
            auto count = qMin<qint64>(capacity - written, decodedEnd_ - firstFrame);
            if (info_.exactFrames)
                count = qMin(count, info_.frames - firstFrame);
            const auto offset = (firstFrame - frameStart_) * info_.channels;
            std::copy_n(samples_.data() + offset, count * info_.channels,
                        interleaved.data() + written * info_.channels);
            firstFrame += count;
            written += static_cast<int>(count);
        }
        return written;
    }

private:
    int restart()
    {
        auto input = std::make_unique<MediaInput>(path_);
        if (const int result = input->open(); result < 0)
            return result;
        input_ = std::move(input);
        frameStart_ = decodedEnd_ = 0;
        awaitingAnchor_ = false;
        return 0;
    }

    qint64 framesFromTime(qint64 timestamp) const
    {
        return av_rescale_q(timestamp, input_->stream->time_base, {1, info_.rate});
    }

    bool seekNear(qint64 target)
    {
        const auto preroll = qint64(info_.rate);
        if (!fastSeek_ || origin_ == AV_NOPTS_VALUE || target <= preroll)
            return false;
        const auto offset = av_rescale_q(target - preroll, {1, info_.rate}, input_->stream->time_base);
        if (offset < 0 || origin_ > std::numeric_limits<qint64>::max() - offset
            || !input_->seek(origin_ + offset))
            return false;
        awaitingAnchor_ = true;
        return true;
    }

    int prepareConversion(const AVFrame &frame)
    {
        if (conversion_ && sampleFormat_ == frame.format && av_channel_layout_compare(&layout_, &frame.ch_layout) == 0)
            return 0;
        swr_free(&conversion_);
        av_channel_layout_uninit(&layout_);
        if (av_channel_layout_copy(&layout_, &frame.ch_layout) < 0)
            return -1;
        sampleFormat_ = static_cast<AVSampleFormat>(frame.format);
        if (swr_alloc_set_opts2(&conversion_, &layout_, AV_SAMPLE_FMT_FLT, info_.rate,
                                &layout_, sampleFormat_, info_.rate, 0, nullptr) < 0
            || swr_init(conversion_) < 0) {
            swr_free(&conversion_);
            return -1;
        }
        return 0;
    }

    int loadFrame()
    {
        const int result = input_->nextFrame();
        if (result == AVERROR_EOF) {
            if (!awaitingAnchor_) {
                info_.frames = decodedEnd_;
                info_.exactFrames = true;
            }
            return 0;
        }
        if (result < 0)
            return -1;
        const auto &frame = *input_->frame;
        if (frame.sample_rate != info_.rate || frame.ch_layout.nb_channels != info_.channels
            || frame.nb_samples <= 0 || frame.nb_samples > 1024 * 1024 || prepareConversion(frame) < 0)
            return -1;
        if (!originKnown_) {
            origin_ = frame.best_effort_timestamp;
            originKnown_ = true;
        }
        frameStart_ = decodedEnd_;
        if (awaitingAnchor_) {
            if (frame.best_effort_timestamp < origin_)
                return -1;
            const auto timestamp = static_cast<quint64>(frame.best_effort_timestamp) - static_cast<quint64>(origin_);
            if (timestamp > static_cast<quint64>(std::numeric_limits<qint64>::max()))
                return -1;
            frameStart_ = framesFromTime(static_cast<qint64>(timestamp));
            if (frameStart_ < 0 || frameStart_ >= info_.frames)
                return -1;
            awaitingAnchor_ = false;
        }
        if (frameStart_ > std::numeric_limits<qint64>::max() - frame.nb_samples)
            return -1;
        samples_.resize(frame.nb_samples * info_.channels);
        auto *output = reinterpret_cast<uint8_t *>(samples_.data());
        std::array<const uint8_t *, 64> planes{};
        const int planeCount = av_sample_fmt_is_planar(sampleFormat_) ? info_.channels : 1;
        std::copy_n(frame.extended_data, planeCount, planes.begin());
        const int converted = swr_convert(conversion_, &output, frame.nb_samples,
                                          planes.data(), frame.nb_samples);
        if (converted != frame.nb_samples)
            return -1;
        for (auto &sample : samples_) {
            if (!std::isfinite(sample))
                sample = 0;
        }
        decodedEnd_ = frameStart_ + converted;
        return converted;
    }

    QString path_;
    std::unique_ptr<MediaInput> input_;
    AudioStream info_;
    std::vector<float> samples_;
    SwrContext *conversion_ = nullptr;
    AVChannelLayout layout_{};
    AVSampleFormat sampleFormat_ = AV_SAMPLE_FMT_NONE;
    qint64 origin_ = AV_NOPTS_VALUE;
    qint64 frameStart_ = 0;
    qint64 decodedEnd_ = 0;
    bool originKnown_ = false;
    bool awaitingAnchor_ = false;
    bool fastSeek_ = false;
};

void appendTags(QList<MetadataField> &tags, const AVDictionary *dictionary, TagEncoding fallback, const QString &language)
{
    const AVDictionaryEntry *entry = nullptr;
    while ((entry = av_dict_get(dictionary, "", entry, AV_DICT_IGNORE_SUFFIX))) {
        const auto label = QString::fromUtf8(entry->key);
        if (std::any_of(tags.cbegin(), tags.cend(), [&label](const MetadataField &tag) {
                return label.compare(tag.key, Qt::CaseInsensitive) == 0;
            }))
            continue;
        const auto value = decodeTag(QByteArrayView(entry->value), fallback, language);
        if (!value.text.isEmpty())
            tags.append({label, label, value.text, value.replaced});
    }
}

AVChannelLayout channelLayout(const AudioStream &stream)
{
    AVChannelLayout layout{};
    if (stream.speakerMask && std::popcount(stream.speakerMask) == stream.channels)
        av_channel_layout_from_mask(&layout, stream.speakerMask);
    else
        av_channel_layout_default(&layout, stream.channels);
    return layout;
}

class MediaConverter final : public AudioConverter
{
public:
    ~MediaConverter() override { swr_free(&context_); }

    int open(const AudioStream &source, const AudioStream &target)
    {
        if (source.channels < 1 || source.channels > 64 || target.channels < 1 || target.channels > 64)
            return AVERROR(EINVAL);
        inputChannels_ = source.channels;
        outputChannels_ = target.channels;
        auto inputLayout = channelLayout(source);
        auto outputLayout = channelLayout(target);
        int result = swr_alloc_set_opts2(&context_, &outputLayout, AV_SAMPLE_FMT_FLT, target.rate,
                                         &inputLayout, AV_SAMPLE_FMT_FLT, source.rate, 0, nullptr);
        if (result >= 0 && av_channel_layout_compare(&inputLayout, &outputLayout) != 0)
            result = av_opt_set_double(context_, "rematrix_maxval", 1.0, 0);
        if (result >= 0 && inputLayout.order == AV_CHANNEL_ORDER_UNSPEC && inputChannels_ != outputChannels_
            && outputChannels_ <= 2) {
            std::array<double, 128> matrix{};
            if (outputChannels_ == 1) {
                std::fill_n(matrix.begin(), inputChannels_, 1.0 / inputChannels_);
            } else {
                const auto center = 1.0 / inputChannels_;
                std::fill_n(matrix.begin(), inputChannels_ * 2, center);
                matrix[0] = center * 2;
                matrix[1] = 0;
                matrix[inputChannels_] = 0;
                matrix[inputChannels_ + 1] = center * 2;
            }
            result = swr_set_matrix(context_, matrix.data(), inputChannels_);
        }
        av_channel_layout_uninit(&inputLayout);
        av_channel_layout_uninit(&outputLayout);
        return result < 0 ? result : swr_init(context_);
    }

    int convert(std::span<const float> input, std::span<float> output) override
    {
        auto *outputPlane = reinterpret_cast<uint8_t *>(output.data());
        const auto *inputPlane = reinterpret_cast<const uint8_t *>(input.data());
        return swr_convert(context_, &outputPlane, int(output.size() / outputChannels_),
                           &inputPlane, int(input.size() / inputChannels_));
    }

private:
    SwrContext *context_ = nullptr;
    int inputChannels_ = 0;
    int outputChannels_ = 0;
};

} // namespace

extern "C" Q_DECL_EXPORT AudioConverter *somium_open_audio_converter(const AudioStream &source,
                                                                    const AudioStream &target, QString &error)
{
    auto converter = std::make_unique<MediaConverter>();
    const auto result = converter->open(source, target);
    if (result < 0) {
        char detail[AV_ERROR_MAX_STRING_SIZE] = {};
        av_strerror(result, detail, sizeof(detail));
        error = QCoreApplication::translate("ClipExport", "Could not configure audio conversion. %1")
            .arg(QString::fromUtf8(detail));
        return nullptr;
    }
    return converter.release();
}

extern "C" Q_DECL_EXPORT AudioDecoder *somium_open_media(const QString &path, QString &error)
{
    auto decoder = std::make_unique<MediaDecoder>(path);
    if (const int result = decoder->open(); result < 0) {
        error = describeError(result);
        return nullptr;
    }
    return decoder.release();
}

extern "C" Q_DECL_EXPORT bool somium_read_media_properties(const QString &path, TagEncoding fallback,
                                                           const QString &language, MediaProperties &properties)
{
    MediaInput input(path);
    if (input.probe() < 0)
        return false;
    const auto &parameters = *input.stream->codecpar;
    const auto *descriptor = avcodec_descriptor_get(parameters.codec_id);
    const bool tracker = input.isContainer("libopenmpt");
    if (tracker) {
        properties.codec = QCoreApplication::translate("AudioDecoder", "Tracker module");
    } else if (descriptor) {
        properties.codec = QString::fromUtf8(descriptor->long_name ? descriptor->long_name : descriptor->name);
        const auto quality = descriptor->props & (AV_CODEC_PROP_LOSSLESS | AV_CODEC_PROP_LOSSY);
        if (quality == AV_CODEC_PROP_LOSSLESS || quality == AV_CODEC_PROP_LOSSY)
            properties.lossless = quality == AV_CODEC_PROP_LOSSLESS;
    }
    properties.sampleRate = parameters.sample_rate;
    properties.channels = parameters.ch_layout.nb_channels;
    properties.bits = bitsPerSample(parameters);
    properties.durationMs = input.durationIn({1, 1000});
    if (!tracker) {
        properties.bitrate = parameters.bit_rate;
        if (properties.bitrate <= 0 && input.format->nb_streams == 1)
            properties.bitrate = input.format->bit_rate;
    }
    char layout[256] = {};
    if (parameters.ch_layout.order != AV_CHANNEL_ORDER_UNSPEC
        && av_channel_layout_describe(&parameters.ch_layout, layout, sizeof(layout)) >= 0)
        properties.layout = QString::fromUtf8(layout);
    appendTags(properties.tags, input.stream->metadata, fallback, language);
    appendTags(properties.tags, input.format->metadata, fallback, language);
    return true;
}

} // namespace somium
