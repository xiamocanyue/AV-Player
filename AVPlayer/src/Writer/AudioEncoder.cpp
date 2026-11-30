#include "AudioEncoder.h"

#include <atomic>
#include <condition_variable>
#include <list>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

#include "Define/FileWriterParameter.h"
#include "Define/AVPacketData.h"
#include "Define/AudioSampleData.h"
#include "Log.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

namespace AV {

static const char* kAudioEncoderTag = "AudioEncoder";

struct AudioEncoder::Impl {
    Impl();
    ~Impl();

    void SetListener(Listener* listener);
    bool Configure(FileWriterParameter& parameters, int flags);
    void NotifyAudioSamples(std::shared_ptr<AudioSampleData> audioSamples);

private:
    void WorkTask();
    void StopThread();
    void PrepareEncodeAudioSamples(std::shared_ptr<AudioSampleData> audioSamples);
    void EncodeAudioSamples(const AVFrame* frame);

    Listener* listener_ptr_{nullptr};
    std::mutex listener_mutex_;

    // AVPacket 队列
    std::list<std::shared_ptr<AudioSampleData>> audio_sample_queue_;
    std::condition_variable queue_cv_;
    std::mutex queue_mutex_;

    std::thread work_thread_;
    std::atomic<bool> is_abort_{false};

    // 编码 & 重采样
    AVCodecContext* encode_ctx_{nullptr};
    SwrContext* swr_ctx_{nullptr};

    // AVPacket & AVFrame
    AVFrame* av_frame_{nullptr};
    AVPacket* av_packet_{nullptr};

    int64_t pts_{0};
};

AudioEncoder::Impl::Impl() { 
    work_thread_ = std::thread(&Impl::WorkTask, this); 
}

AudioEncoder::Impl::~Impl() {
    StopThread();

    if (av_frame_) av_frame_free(&av_frame_);
    if (av_packet_) av_packet_free(&av_packet_);
    if (encode_ctx_) avcodec_free_context(&encode_ctx_);
    if (swr_ctx_) swr_free(&swr_ctx_);
}

void AudioEncoder::Impl::SetListener(Listener* listener) {
    std::lock_guard<std::mutex> lock(listener_mutex_);
    listener_ptr_ = listener;
}

bool AudioEncoder::Impl::Configure(FileWriterParameter& parameters, int flags) {
    const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_AAC);
    if (!codec) return false;

    encode_ctx_ = avcodec_alloc_context3(codec);
    if (!encode_ctx_) return false;

    encode_ctx_->sample_rate = parameters.sample_rate;
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 28, 100)
    av_channel_layout_default(&encode_ctx_->ch_layout, parameters.channels);
#else
    encode_ctx_->channel_layout = av_get_default_channel_layout(parameters.channels);
    encode_ctx_->channels = parameters.channels;
#endif
    encode_ctx_->sample_fmt = AV_SAMPLE_FMT_FLTP;
    encode_ctx_->bit_rate = 128000;
    encode_ctx_->frame_size = 1024;

    if (avcodec_open2(encode_ctx_, codec, nullptr) < 0) return false;

    av_packet_ = av_packet_alloc();
    if (!av_packet_) return false;

    av_frame_ = av_frame_alloc();
    if (!av_frame_) return false;

    av_frame_->nb_samples = encode_ctx_->frame_size;
    av_frame_->format = encode_ctx_->sample_fmt;
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 28, 100)
    av_channel_layout_copy(&av_frame_->ch_layout, &encode_ctx_->ch_layout);
#else
    av_frame_->channel_layout = encode_ctx_->channel_layout;
    av_frame_->channels = encode_ctx_->channels;
#endif
    av_frame_->sample_rate = encode_ctx_->sample_rate;
    int ret = av_frame_get_buffer(av_frame_, 0);
    if (ret < 0) return false;

    swr_ctx_ = swr_alloc();
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 28, 100)
    AVChannelLayout in_ch = AV_CHANNEL_LAYOUT_STEREO;
    AVChannelLayout out_ch;
    av_channel_layout_copy(&out_ch, &encode_ctx_->ch_layout);
    swr_alloc_set_opts2(&swr_ctx_, &out_ch, encode_ctx_->sample_fmt, encode_ctx_->sample_rate,
                        &in_ch, AV_SAMPLE_FMT_S16, parameters.sample_rate, 0, nullptr);
#else
    av_opt_set_int(swr_ctx_, "in_channel_layout", AV_CH_LAYOUT_STEREO, 0);
    av_opt_set_int(swr_ctx_, "in_sample_rate", parameters.sample_rate, 0);
    av_opt_set_sample_fmt(swr_ctx_, "in_sample_fmt", AV_SAMPLE_FMT_S16, 0);
    av_opt_set_int(swr_ctx_, "out_channel_layout", encode_ctx_->channel_layout, 0);
    av_opt_set_int(swr_ctx_, "out_sample_rate", encode_ctx_->sample_rate, 0);
    av_opt_set_sample_fmt(swr_ctx_, "out_sample_fmt", encode_ctx_->sample_fmt, 0);
#endif

    if (swr_init(swr_ctx_) < 0) return false;

    return true;
}

void AudioEncoder::Impl::NotifyAudioSamples(std::shared_ptr<AudioSampleData> audioSamples) {
    if (!audioSamples) return;
    std::lock_guard<std::mutex> lock(queue_mutex_);
    audio_sample_queue_.push_back(audioSamples);
    queue_cv_.notify_all();
}

void AudioEncoder::Impl::WorkTask() {
    while(true) {
        {
            std::unique_lock<std::mutex> lock(queue_mutex_);
            queue_cv_.wait(lock, [this] { return is_abort_ || !audio_sample_queue_.empty(); });
            if (is_abort_) break;
        }

        std::shared_ptr<AudioSampleData> audioSamples;
        {
            std::lock_guard<std::mutex> lock(queue_mutex_);
            if (audio_sample_queue_.empty()) return;

            audioSamples = audio_sample_queue_.front();
            audio_sample_queue_.pop_front();
        }

        if (audioSamples) {
            auto isEndOfStream = audioSamples->flags & AVFrameFlag::kEOS;
            isEndOfStream ? EncodeAudioSamples(nullptr) : PrepareEncodeAudioSamples(audioSamples);
        }
    }

    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        audio_sample_queue_.clear();
    }
}

void AudioEncoder::Impl::StopThread() {
    is_abort_ = true;
    queue_cv_.notify_all();
    if (work_thread_.joinable()) work_thread_.join();
}

void AudioEncoder::Impl::PrepareEncodeAudioSamples(std::shared_ptr<AudioSampleData> audioSamples) {
    if (!av_frame_ || !av_packet_) return;

    int ret = av_frame_make_writable(av_frame_);
    if (ret < 0) return;

    // 重采样时需要为每个声道分配输入数据
    const uint8_t* inData[1];                                                    // 输入的双声道数据
    inData[0] = reinterpret_cast<const uint8_t*>(audioSamples->pcm_data.data());  // 输入交织的 PCM 数据

    // `swr_convert` 需要将每个声道的数据分离开
    uint8_t* outData[2] = {av_frame_->data[0], av_frame_->data[1]};  // 输出两个声道的 FLTP 数据

    // 计算输入样本数，交织数据的总样本数需要除以声道数
    int inSamples = audioSamples->pcm_data.size() / audioSamples->channels;

    // 重采样，将交织的 S16 数据转换为 FLTP 格式
    int outSamples = swr_convert(swr_ctx_, outData, av_frame_->nb_samples, inData, inSamples);
    if (outSamples < 0) {
        LOGE(kAudioEncoderTag, "Error while resampling.");
        return;
    }

    // 设置帧的时间戳
    av_frame_->pts = pts_;
    EncodeAudioSamples(av_frame_);
    pts_ += av_frame_->nb_samples;
}

void AudioEncoder::Impl::EncodeAudioSamples(const AVFrame* avFrame) {
    int ret = avcodec_send_frame(encode_ctx_, avFrame);
    if (ret < 0) return;

    while (ret >= 0) {
        ret = avcodec_receive_packet(encode_ctx_, av_packet_);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
            return;
        } else if (ret < 0) {
            LOGE(kAudioEncoderTag, "Error encoding audio frame: %d", ret);
            return;
        }

        auto avPacket = std::make_shared<AVPacketData>(av_packet_clone(av_packet_));
        avPacket->time_base = encode_ctx_->time_base;

        std::lock_guard<std::mutex> lock(listener_mutex_);
        if (listener_ptr_) listener_ptr_->OnAudioEncoderNotifyPacket(avPacket);

        av_packet_unref(av_packet_);
    }

    if (!avFrame) {
        std::lock_guard<std::mutex> lock(listener_mutex_);
        if (listener_ptr_) listener_ptr_->OnAudioEncoderNotifyFinished();
    }
}

AudioEncoder::AudioEncoder() : impl_ptr_(std::make_unique<Impl>()) {}

AudioEncoder::~AudioEncoder() = default;

void AudioEncoder::SetListener(Listener* listener) { impl_ptr_->SetListener(listener); }

bool AudioEncoder::Configure(FileWriterParameter& parameters, int flags) {
    return impl_ptr_->Configure(parameters, flags);
}

void AudioEncoder::NotifyAudioSamples(std::shared_ptr<AudioSampleData> audioSamples) {
    impl_ptr_->NotifyAudioSamples(std::move(audioSamples));
}

}  ;
