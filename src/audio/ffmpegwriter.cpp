#include "audio/recording.h"

#include "audio/decoder.h"
#include <QCoreApplication>
#include <QFile>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
}

#include <algorithm>
#include <bit>
#include <cerrno>
#include <cmath>

namespace somium {
namespace {

QString describeError(int code)
{
    char detail[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(code, detail, sizeof(detail));
    return QCoreApplication::translate("PlaybackRecording", "Could not write rendered audio. %1")
        .arg(QString::fromUtf8(detail));
}

#if FF_API_AVIO_WRITE_NONCONST
int writeBytes(void *opaque, uint8_t *bytes, int size)
#else
int writeBytes(void *opaque, const uint8_t *bytes, int size)
#endif
{
    auto &file = *static_cast<QFile *>(opaque);
    return file.write(reinterpret_cast<const char *>(bytes), size) == size ? size : AVERROR(EIO);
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

class MediaRecordingEncoder final : public RecordingEncoder
{
public:
    ~MediaRecordingEncoder() override
    {
        av_packet_free(&packet_);
        av_frame_free(&frame_);
        avcodec_free_context(&codec_);
        avformat_free_context(mux_);
        if (io_) {
            av_freep(&io_->buffer);
            avio_context_free(&io_);
        }
    }

    int open(QFile &file, const AudioStream &source, RecordingFormat format)
    {
        flac_ = format == RecordingFormat::Flac;
        const auto codecId = flac_ ? AV_CODEC_ID_FLAC : AV_CODEC_ID_PCM_F32LE;
        if (source.rate <= 0 || source.channels <= 0 || (flac_ && source.channels > 8))
            return AVERROR(EINVAL);
        const auto *encoder = avcodec_find_encoder(codecId);
        if (!encoder)
            return AVERROR_ENCODER_NOT_FOUND;
        auto result = avformat_alloc_output_context2(&mux_, nullptr, flac_ ? "flac" : "wav", nullptr);
        if (result < 0 || !mux_)
            return result < 0 ? result : AVERROR(ENOMEM);
        if (!flac_) {
            result = av_opt_set(mux_->priv_data, "rf64", "auto", 0);
            if (result < 0)
                return result;
        }

        auto *stream = avformat_new_stream(mux_, nullptr);
        codec_ = avcodec_alloc_context3(encoder);
        packet_ = av_packet_alloc();
        frame_ = av_frame_alloc();
        if (!stream || !codec_ || !packet_ || !frame_)
            return AVERROR(ENOMEM);
        codec_->sample_fmt = flac_ ? AV_SAMPLE_FMT_S32 : AV_SAMPLE_FMT_FLT;
        codec_->bits_per_raw_sample = flac_ ? 24 : 32;
        codec_->sample_rate = source.rate;
        codec_->time_base = stream->time_base = {1, source.rate};
        codec_->thread_count = 1;
        channels_ = source.channels;
        if (source.speakerMask && std::popcount(source.speakerMask) == channels_)
            av_channel_layout_from_mask(&codec_->ch_layout, source.speakerMask);
        else
            av_channel_layout_default(&codec_->ch_layout, channels_);
        if (mux_->oformat->flags & AVFMT_GLOBALHEADER)
            codec_->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        if ((result = avcodec_open2(codec_, encoder, nullptr)) < 0
            || (result = avcodec_parameters_from_context(stream->codecpar, codec_)) < 0
            || (result = av_channel_layout_copy(&frame_->ch_layout, &codec_->ch_layout)) < 0)
            return result;
        frame_->format = codec_->sample_fmt;
        frame_->sample_rate = source.rate;
        frame_->nb_samples = blockFrames_ = codec_->frame_size > 0 ? codec_->frame_size : 1024;
        if ((result = av_frame_get_buffer(frame_, 0)) < 0)
            return result;

        constexpr int ioSize = 32 * 1024;
        auto *bytes = static_cast<uint8_t *>(av_malloc(ioSize));
        if (!bytes)
            return AVERROR(ENOMEM);
        io_ = avio_alloc_context(bytes, ioSize, 1, &file, nullptr, writeBytes, seekBytes);
        if (!io_) {
            av_free(bytes);
            return AVERROR(ENOMEM);
        }
        mux_->pb = io_;
        mux_->flags |= AVFMT_FLAG_CUSTOM_IO;
        return avformat_write_header(mux_, nullptr);
    }

    bool append(std::span<const float> samples, QString &error) override
    {
        if (samples.size() % channels_ != 0) {
            error = describeError(AVERROR(EINVAL));
            return false;
        }
        while (!samples.empty()) {
            if (filled_ == 0) {
                const int result = av_frame_make_writable(frame_);
                if (result < 0) {
                    error = describeError(result);
                    return false;
                }
            }
            const auto count = std::min<int>(static_cast<int>(samples.size() / channels_), blockFrames_ - filled_);
            const auto input = samples.first(count * channels_);
            if (flac_) {
                auto *destination = reinterpret_cast<int32_t *>(frame_->data[0]) + filled_ * channels_;
                std::transform(input.begin(), input.end(), destination, [](float sample) {
                    constexpr double scale = 8388608;
                    const double value = std::isfinite(sample) ? sample : 0.0;
                    return static_cast<int32_t>(std::clamp(std::round(value * scale), -scale, scale - 1)) * 256;
                });
            } else {
                std::copy(input.begin(), input.end(), reinterpret_cast<float *>(frame_->data[0]) + filled_ * channels_);
            }
            filled_ += count;
            samples = samples.subspan(input.size());
            if (filled_ == blockFrames_ && !flushFrame(error))
                return false;
        }
        return true;
    }

    bool finalize(QString &error) override
    {
        if (filled_ > 0 && !flushFrame(error))
            return false;
        auto result = send(nullptr);
        if (result >= 0)
            result = av_write_trailer(mux_);
        avio_flush(io_);
        if (result >= 0)
            result = io_->error;
        if (result >= 0)
            return true;
        error = describeError(result);
        return false;
    }

private:
    bool flushFrame(QString &error)
    {
        frame_->nb_samples = filled_;
        frame_->pts = written_;
        const int result = send(frame_);
        if (result < 0) {
            error = describeError(result);
            return false;
        }
        written_ += filled_;
        filled_ = 0;
        return true;
    }

    int send(AVFrame *frame)
    {
        auto result = avcodec_send_frame(codec_, frame);
        if (result < 0)
            return result;
        while ((result = avcodec_receive_packet(codec_, packet_)) >= 0) {
            packet_->stream_index = 0;
            av_packet_rescale_ts(packet_, codec_->time_base, mux_->streams[0]->time_base);
            result = av_interleaved_write_frame(mux_, packet_);
            if (result < 0)
                return result;
        }
        return result == AVERROR(EAGAIN) || result == AVERROR_EOF ? 0 : result;
    }

    AVFormatContext *mux_ = nullptr;
    AVIOContext *io_ = nullptr;
    AVCodecContext *codec_ = nullptr;
    AVFrame *frame_ = nullptr;
    AVPacket *packet_ = nullptr;
    int channels_ = 0;
    int blockFrames_ = 0;
    int filled_ = 0;
    qint64 written_ = 0;
    bool flac_ = false;
};

} // namespace

extern "C" Q_DECL_EXPORT RecordingEncoder *somium_open_recording_encoder(QFile &file, const AudioStream &source,
                                                                        RecordingFormat format, QString &error)
{
    auto encoder = std::make_unique<MediaRecordingEncoder>();
    if (const auto result = encoder->open(file, source, format); result < 0) {
        error = describeError(result);
        return nullptr;
    }
    return encoder.release();
}

} // namespace somium
