#include "AudioDecoder.h"

#include <atomic>
#include <functional>
#include <list>
#include <mutex>
#include <thread>
#include <utility>

#include "Core/SyncNotify.h"
#include "Define/AVPacketData.h"
#include "Define/AudioSampleData.h"
#include "Log.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

static const char* kAudioDecoderTag = "AudioDecoder";

namespace AV {

struct AudioDecoder::Impl {
    Impl(unsigned int channels, unsigned int sampleRate);
    ~Impl();

    void SetListener(Listener* listener);
    void SetStream(AVStream* stream);
    void Decode(std::shared_ptr<AVPacketData> packet);
    void Start();
    void Pause();
    void Stop();

private:
    void WorkTask();
    void CheckFlushPacket();
    void DecodeAVPacket();
    void ReleaseAudioPipelineResource();
    void CleanupContext();

    unsigned int target_channels_;
    unsigned int target_sample_rate_;

    // 数据回调
    AudioDecoder::Listener* listener_ptr_{nullptr};
    std::mutex listener_mutex_;

    // 解码 & 重采样
    std::mutex codec_context_mutex_;
    AVCodecContext* codec_ctx_ptr_{nullptr};  // 解码器上下文
    SwrContext* swr_ctx_ptr_{nullptr};        // 重采样上下文
    AVRational time_base_{AVRational{1, 1}};
    int64_t discard_before_pts_{AV_NOPTS_VALUE};

    // AVPacket 队列
    std::list<std::shared_ptr<AVPacketData>> packet_queue_;
    std::mutex packet_queue_mutex_;

    SyncNotify sync_notify_;

    std::shared_ptr<std::thread> work_thread_ptr_;
    std::atomic<bool> is_pause_{true};
    std::atomic<bool> is_abort_{false};

    static constexpr int kPipelineResourceCount = 8;
    std::atomic<int> pipeline_resource_count_{kPipelineResourceCount};
    std::shared_ptr<std::function<void()>> pipeline_release_callback_ptr_;
};


AudioDecoder::Impl::Impl(unsigned int channels, unsigned int sampleRate)
    : target_channels_(channels), target_sample_rate_(sampleRate) {
    pipeline_release_callback_ptr_ = std::make_shared<std::function<void()>>([&]() { ReleaseAudioPipelineResource(); });
    Start();
}

AudioDecoder::Impl::~Impl() {
    Stop();

    std::lock_guard<std::mutex> lock(codec_context_mutex_);
    CleanupContext();
}

void AudioDecoder::Impl::SetListener(Listener* listener) {
    std::lock_guard<std::mutex> lock(listener_mutex_);
    listener_ptr_ = listener;
}

void AudioDecoder::Impl::SetStream(AVStream* stream) {
    if (!stream) return;

    {
        std::lock_guard<std::mutex> lock(packet_queue_mutex_);
        packet_queue_.clear();
    }
    pipeline_resource_count_ = kPipelineResourceCount;
    discard_before_pts_ = AV_NOPTS_VALUE;
    std::lock_guard<std::mutex> lock(codec_context_mutex_);
    CleanupContext();

    codec_ctx_ptr_ = avcodec_alloc_context3(nullptr);
    if (avcodec_parameters_to_context(codec_ctx_ptr_, stream->codecpar) < 0) {
        LOGE(kAudioDecoderTag, "Failed to copy codec parameters to decoder context.");
        return;
    }

    const AVCodec* codec = avcodec_find_decoder(codec_ctx_ptr_->codec_id);
    if (!codec) {
        LOGE(kAudioDecoderTag, "Codec not found.");
        return;
    }

    if (avcodec_open2(codec_ctx_ptr_, codec, nullptr) < 0) {
        LOGE(kAudioDecoderTag, "Failed to open codec.");
        return;
    }

    int64_t out_ch_layout = av_get_default_channel_layout(target_channels_);
    int64_t in_ch_layout = av_get_default_channel_layout(codec_ctx_ptr_->channels);
    swr_ctx_ptr_ = swr_alloc_set_opts(nullptr, out_ch_layout, AV_SAMPLE_FMT_S16, target_sample_rate_, 
                                        in_ch_layout, codec_ctx_ptr_->sample_fmt, codec_ctx_ptr_->sample_rate,
                                        0, nullptr);

    if (!swr_ctx_ptr_ || swr_init(swr_ctx_ptr_) < 0) {
        LOGE(kAudioDecoderTag, "Failed to initialize resampler.");
        return;
    }

    time_base_ = stream->time_base;
}


void AudioDecoder::Impl::Decode(std::shared_ptr<AVPacketData> packet) {
    if (!packet) return;

    std::lock_guard<std::mutex> lock(packet_queue_mutex_);
    if (packet->flags & AVFrameFlag::kFlush) {
        packet_queue_.clear();
    }
    packet_queue_.push_back(packet);
    sync_notify_.Notify();
}

void AudioDecoder::Impl::Start() {
    if (work_thread_ptr_ && work_thread_ptr_->joinable()) {
        is_pause_ = false;
        sync_notify_.Notify();
        return;
    }
    is_abort_ = false;
    is_pause_ = false;
    work_thread_ptr_ = std::make_shared<std::thread>(&Impl::WorkTask, this);
    sync_notify_.Notify();
}

void AudioDecoder::Impl::Pause() { is_pause_ = true; }

void AudioDecoder::Impl::Stop() {
    is_abort_ = true;
    sync_notify_.Notify();
    if (work_thread_ptr_ && work_thread_ptr_->joinable()) work_thread_ptr_->join();
    work_thread_ptr_.reset();
}

void AudioDecoder::Impl::WorkTask() {
    while (!is_abort_) {
        bool has_packet = false;
        bool has_flush = false;
        {
            std::lock_guard<std::mutex> lock(packet_queue_mutex_);
            if (!packet_queue_.empty()) {
                has_packet = true;
                has_flush = (packet_queue_.front()->flags & AVFrameFlag::kFlush) != 0;
            }
        }

        if (has_flush) {
            CheckFlushPacket();
            continue;
        }

        if (!is_pause_ && has_packet && pipeline_resource_count_.load() > 0) {
            DecodeAVPacket();
            continue;
        }

        // 仅在暂停、输入队列为空或输出配额耗尽时才等待唤醒，避免每解 1 包无条件休眠
        sync_notify_.Wait(10);
    }

    {
        std::lock_guard<std::mutex> lock(packet_queue_mutex_);
        packet_queue_.clear();
    }
}

void AudioDecoder::Impl::CheckFlushPacket() {
    std::lock_guard<std::mutex> lock(packet_queue_mutex_);
    if (packet_queue_.empty()) return;

    auto packet = packet_queue_.front();
    if (packet->flags & AVFrameFlag::kFlush) {
        packet_queue_.pop_front();
        discard_before_pts_ = packet->discard_before_pts;
        if (codec_ctx_ptr_) avcodec_flush_buffers(codec_ctx_ptr_);

        auto audioSamples = std::make_shared<AudioSampleData>();
        audioSamples->flags |= AVFrameFlag::kFlush;
        std::lock_guard<std::mutex> lock(listener_mutex_);
        if (listener_ptr_) listener_ptr_->OnNotifyAudioSamples(audioSamples);
    }
}

void AudioDecoder::Impl::DecodeAVPacket() {
    std::shared_ptr<AVPacketData> packet;
    {
        std::lock_guard<std::mutex> lock(packet_queue_mutex_);
        if (packet_queue_.empty()) return;

        if (packet_queue_.front()->flags & AVFrameFlag::kFlush) return;
        packet = packet_queue_.front();
        packet_queue_.pop_front();
    }

    if (!codec_ctx_ptr_ || !swr_ctx_ptr_ || avcodec_send_packet(codec_ctx_ptr_, packet->av_packet_ptr) < 0) {
        LOGE(kAudioDecoderTag, "Error sending audio packet for decoding.");
        return;
    }

    AVFrame* frame = av_frame_alloc();
    if (!frame) {
        LOGE(kAudioDecoderTag, "Could not allocate audio frame.");
        return;
    }
    while (avcodec_receive_frame(codec_ctx_ptr_, frame) >= 0) {
        if (frame->pts != AV_NOPTS_VALUE && frame->pts < discard_before_pts_) continue;
        discard_before_pts_ = AV_NOPTS_VALUE;
        int dst_nb_samples =
            av_rescale_rnd(swr_get_delay(swr_ctx_ptr_, codec_ctx_ptr_->sample_rate) + frame->nb_samples,
                           target_sample_rate_, codec_ctx_ptr_->sample_rate, AV_ROUND_UP);
        int buffer_size = av_samples_get_buffer_size(nullptr, target_channels_, dst_nb_samples, AV_SAMPLE_FMT_S16, 1);
        uint8_t* buffer = (uint8_t*)av_malloc(buffer_size);

        int ret = swr_convert(swr_ctx_ptr_, &buffer, dst_nb_samples, (const uint8_t**)frame->data, frame->nb_samples);
        if (ret < 0) {
            LOGE(kAudioDecoderTag, "Error while converting.");
            av_free(buffer);
            av_frame_free(&frame);
            return;
        }

        std::shared_ptr<AudioSampleData> samples = std::make_shared<AudioSampleData>();
        samples->channels = target_channels_;
        samples->sample_rate = target_sample_rate_;
        samples->pts = frame->pts;
        samples->duration = frame->pkt_duration;
        samples->timebase_num = time_base_.num;
        samples->timebase_den = time_base_.den;
        // 例如 48 kHz 的 HLS 音轨重采样后，实际输出可能小于缓冲区容量。
        const auto* pcm = reinterpret_cast<const int16_t*>(buffer);
        samples->pcm_data.assign(pcm, pcm + ret * target_channels_);
        samples->release_callback_ptr = pipeline_release_callback_ptr_;
        av_free(buffer);

        --pipeline_resource_count_;
        std::lock_guard<std::mutex> lock(listener_mutex_);
        if (listener_ptr_) listener_ptr_->OnNotifyAudioSamples(samples);
    }

    av_frame_free(&frame);
    if (packet->flags & AVFrameFlag::kEOS) {
        auto end = std::make_shared<AudioSampleData>();
        end->flags = AVFrameFlag::kEOS;
        std::lock_guard<std::mutex> listener_lock(listener_mutex_);
        if (listener_ptr_) listener_ptr_->OnNotifyAudioSamples(end);
    }
}



void AudioDecoder::Impl::ReleaseAudioPipelineResource() {
    ++pipeline_resource_count_;
    sync_notify_.Notify();
}

void AudioDecoder::Impl::CleanupContext() {
    if (codec_ctx_ptr_) avcodec_free_context(&codec_ctx_ptr_);
    if (swr_ctx_ptr_) swr_free(&swr_ctx_ptr_);
}

AudioDecoder::AudioDecoder(unsigned int channels, unsigned int sampleRate) : impl_ptr_(std::make_unique<Impl>(channels, sampleRate)) {}

AudioDecoder::~AudioDecoder() = default;

void AudioDecoder::SetListener(Listener* listener) { impl_ptr_->SetListener(listener); }

void AudioDecoder::SetStream(AVStream* stream) { impl_ptr_->SetStream(stream); }

void AudioDecoder::Decode(std::shared_ptr<AVPacketData> packet) { impl_ptr_->Decode(std::move(packet)); }

void AudioDecoder::Start() { impl_ptr_->Start(); }

void AudioDecoder::Pause() { impl_ptr_->Pause(); }

void AudioDecoder::Stop() { impl_ptr_->Stop(); }

};