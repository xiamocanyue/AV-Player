#include "VideoDecoder.h"

#include <atomic>
#include <functional>
#include <list>
#include <mutex>
#include <thread>
#include <utility>

#include "Core/SyncNotify.h"
#include "Define/AVPacketData.h"
#include "Define/VideoFrameData.h"
#include "Log.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h> // for av_hw_frame_transfer_data
#include <libavutil/imgutils.h>  // Include this header for av_image_get_buffer_size and av_image_fill_arrays
#include <libswscale/swscale.h>
}

static const char *kVideoDecoderTag = "VideoDecoder";

namespace AV {

struct VideoDecoder::Impl {
    Impl();
    ~Impl();

    void SetListener(Listener *listener);
    void SetStream(struct AVStream *stream);
    void Decode(std::shared_ptr<AVPacketData> packet);
    void Start();
    void Pause();
    void Stop();

    int GetVideoWidth();
    int GetVideoHeight();

    void SetUseGpu(bool useGpu);
    bool IsUsingGpu();

private:
    void WorkTask();
    void CheckFlushPacket();
    void DecodeAVPacket();
    void ReleaseVideoPipelineResource();
    void CleanupContext();
    // 数据回调
    VideoDecoder::Listener *listener_ptr_{nullptr};
    std::recursive_mutex listener_mutex_;

    // 解码 & 缩放
    std::mutex codec_context_mutex_;
    AVCodecContext *codec_ctx_ptr_{nullptr}; // 解码器上下文
    AVBufferRef *gpu_ctx_ptr_{nullptr};      // CUDA 硬件设备上下文（GPU 解码时创建）
    SwsContext *sws_ctx_ptr{nullptr};        // 缩放上下文（仅 CPU 路径使用）
    AVRational time_base_{AVRational{1, 1}};
    int64_t discard_before_pts_{AV_NOPTS_VALUE};
    bool is_use_gpu_{false};     // 是否使用 GPU 解码（默认 false）
    bool is_gpu_decoder_{false}; // 实际使用的是否为 GPU 解码器

    bool OpenCodec(const AVStream *stream, bool useGpu);

    // AVPacket 队列
    std::list<std::shared_ptr<AVPacketData>> packet_queue_;
    std::mutex packet_queue_mutex_;

    SyncNotify sync_notify_;
    std::shared_ptr<std::thread> work_thread_;
    std::atomic<bool> is_pause_{true};
    std::atomic<bool> is_abort_{false};

    static constexpr int kPipelineResourceCount = 6;
    std::atomic<int> pipeline_resource_count_{kPipelineResourceCount};
    std::shared_ptr<std::function<void()>> pipeline_release_callback_ptr_;
};

VideoDecoder::Impl::Impl() {
    pipeline_release_callback_ptr_ = std::make_shared<std::function<void()>>([&]() { ReleaseVideoPipelineResource(); });
    Start();
}

VideoDecoder::Impl::~Impl() {
    Stop();
    std::lock_guard<std::mutex> lock(codec_context_mutex_);
    CleanupContext();
}

void VideoDecoder::Impl::SetListener(Listener *listener) {
    std::lock_guard<std::recursive_mutex> lock(listener_mutex_);
    listener_ptr_ = listener;
}

void VideoDecoder::Impl::SetStream(struct AVStream *stream) {
    if (!stream)
        return;
    {
        std::lock_guard<std::mutex> lock(packet_queue_mutex_);
        packet_queue_.clear();
    }
    pipeline_resource_count_ = kPipelineResourceCount;
    discard_before_pts_ = AV_NOPTS_VALUE;
    std::lock_guard<std::mutex> lock(codec_context_mutex_);
    CleanupContext();

    // GPU 解码仅在开关打开且为 H.264 时启用，其余情况走原有 CPU 软解路径
    const bool useGpu = is_use_gpu_ && stream->codecpar->codec_id == AV_CODEC_ID_H264;
    if (OpenCodec(stream, useGpu))
        time_base_ = stream->time_base;
}

bool VideoDecoder::Impl::OpenCodec(const AVStream *stream, bool useGpu) {
    const AVCodec *codec = nullptr;
    is_gpu_decoder_ = false;

    if (useGpu) {
        codec = avcodec_find_decoder_by_name("h264_cuvid");
        if (codec) {
            is_gpu_decoder_ = true;
            LOGI(kVideoDecoderTag, "Using GPU decoder: h264_cuvid");
        } else {
            LOGW(kVideoDecoderTag, "GPU decoder (h264_cuvid) not found, fallback to CPU");
        }
    }
    if (!codec) {
        codec = avcodec_find_decoder(stream->codecpar->codec_id);
        if (codec)
            LOGI(kVideoDecoderTag, "Using CPU decoder: %s", codec->name);
    }
    if (!codec)
        return false;

    codec_ctx_ptr_ = avcodec_alloc_context3(codec);
    if (!codec_ctx_ptr_)
        return false;

    if (avcodec_parameters_to_context(codec_ctx_ptr_, stream->codecpar) < 0) {
        avcodec_free_context(&codec_ctx_ptr_);
        return false;
    }

    if (is_gpu_decoder_) {
        // 标准硬件解码流程：显式创建 CUDA 设备上下文并挂到解码器上。
        // h264_cuvid 内部会自建上下文，但显式创建可保证解码与 CUDA-GL 互操作使用
        // 同一个 CUDA 上下文（vaapi/d3d11va 等硬解同样依赖该字段）。
        if (av_hwdevice_ctx_create(&gpu_ctx_ptr_, AV_HWDEVICE_TYPE_CUDA, nullptr, nullptr, 0) < 0) {
            LOGW(kVideoDecoderTag, "Failed to create CUDA device context, fallback to CPU decoder");
            avcodec_free_context(&codec_ctx_ptr_);
            is_gpu_decoder_ = false;

            codec = avcodec_find_decoder(stream->codecpar->codec_id);
            if (!codec)
                return false;

            codec_ctx_ptr_ = avcodec_alloc_context3(codec);
            if (!codec_ctx_ptr_)
                return false;

            if (avcodec_parameters_to_context(codec_ctx_ptr_, stream->codecpar) < 0) {
                avcodec_free_context(&codec_ctx_ptr_);
                return false;
            }
        } else {
            codec_ctx_ptr_->hw_device_ctx = av_buffer_ref(gpu_ctx_ptr_);
        }
    }

    if (avcodec_open2(codec_ctx_ptr_, codec, nullptr) < 0) {
        avcodec_free_context(&codec_ctx_ptr_);
        av_buffer_unref(&gpu_ctx_ptr_);
        is_gpu_decoder_ = false;
        return false;
    }

    return true;
}

void VideoDecoder::Impl::Decode(std::shared_ptr<AVPacketData> packet) {
    if (!packet)
        return;

    std::lock_guard<std::mutex> lock(packet_queue_mutex_);
    if (packet->flags & AVFrameFlag::kFlush) {
        packet_queue_.clear();
    }

    packet_queue_.push_back(packet);
    sync_notify_.Notify();
}

void VideoDecoder::Impl::Start() {
    if (work_thread_ && work_thread_->joinable()) {
        is_pause_ = false;
        sync_notify_.Notify();
        return;
    }

    is_abort_ = false;
    is_pause_ = false;
    work_thread_ = std::make_shared<std::thread>(&Impl::WorkTask, this);
    sync_notify_.Notify();
}

void VideoDecoder::Impl::Pause() { is_pause_ = true; }

void VideoDecoder::Impl::Stop() {
    is_abort_ = true;
    sync_notify_.Notify();
    if (work_thread_ && work_thread_->joinable())
        work_thread_->join();
    work_thread_.reset();
}

int VideoDecoder::Impl::GetVideoWidth() {
    std::lock_guard<std::mutex> lock(codec_context_mutex_);
    return codec_ctx_ptr_ ? codec_ctx_ptr_->width : 0;
}

int VideoDecoder::Impl::GetVideoHeight() {
    std::lock_guard<std::mutex> lock(codec_context_mutex_);
    return codec_ctx_ptr_ ? codec_ctx_ptr_->height : 0;
}

void VideoDecoder::Impl::WorkTask() {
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

        // 仅在暂停、输入队列为空或输出帧配额耗尽时才等待唤醒，避免每解 1 包无条件休眠
        sync_notify_.Wait(10);
    }

    {
        std::lock_guard<std::mutex> lock(packet_queue_mutex_);
        packet_queue_.clear();
    }
}

void VideoDecoder::Impl::CheckFlushPacket() {
    std::lock_guard<std::mutex> lock(packet_queue_mutex_);
    if (packet_queue_.empty())
        return;

    auto packet = packet_queue_.front();
    if (packet->flags & AVFrameFlag::kFlush) {
        packet_queue_.pop_front();
        discard_before_pts_ = packet->discard_before_pts;
        if (codec_ctx_ptr_)
            avcodec_flush_buffers(codec_ctx_ptr_);

        auto video_frame = std::make_shared<VideoFrameData>();
        video_frame->flags |= AVFrameFlag::kFlush;
        std::lock_guard<std::recursive_mutex> lock(listener_mutex_);
        if (listener_ptr_)
            listener_ptr_->OnNotifyVideoFrame(video_frame);
    }
}

void VideoDecoder::Impl::DecodeAVPacket() {
    std::shared_ptr<AVPacketData> packet;
    {
        std::lock_guard<std::mutex> lock(packet_queue_mutex_);
        if (packet_queue_.empty())
            return;

        if (packet_queue_.front()->flags & AVFrameFlag::kFlush) return;
        packet = packet_queue_.front();
        packet_queue_.pop_front();
    }

    std::lock_guard<std::mutex> lock(codec_context_mutex_);
    if (!codec_ctx_ptr_ || avcodec_send_packet(codec_ctx_ptr_, packet->av_packet_ptr) < 0) {
        LOGE(kVideoDecoderTag, "Error sending video packet for decoding.");
        return;
    }

    AVFrame *frame = av_frame_alloc();
    if (!frame) {
        LOGE(kVideoDecoderTag, "Could not allocate video frame.");
        return;
    }

    while (true) {
        int ret = avcodec_receive_frame(codec_ctx_ptr_, frame);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
            break;
        } else if (ret < 0) {
            LOGE(kVideoDecoderTag, "Error during decoding.");
            av_frame_free(&frame);
            return;
        }

        if (frame->pts != AV_NOPTS_VALUE && frame->pts < discard_before_pts_) continue;
        discard_before_pts_ = AV_NOPTS_VALUE;
        // GPU 解码帧：直接把 CUDA 硬件帧交给管线，由 CUDA-GL 互操作完成转换与上屏，
        // 避免 av_hw_frame_transfer_data(GPU→CPU) + sws_scale(CPU) + glTexImage2D(CPU→GPU) 往返拷贝。
        if (frame->format == AV_PIX_FMT_CUDA && frame->hw_frames_ctx) {
            AVFrame *hw_frame = av_frame_alloc();
            if (!hw_frame) {
                av_frame_free(&frame);
                return;
            }
            av_frame_move_ref(hw_frame, frame); // 转移所有权，frame 可继续接收下一帧

            auto video_frame = std::make_shared<VideoFrameData>();
            video_frame->width = hw_frame->width;
            video_frame->height = hw_frame->height;
            video_frame->pts = hw_frame->pts;
            video_frame->duration = hw_frame->pkt_duration;
            video_frame->timebase_num = time_base_.num;
            video_frame->timebase_den = time_base_.den;
            video_frame->pix_format = hw_frame->format;
            video_frame->hardware_frame = std::shared_ptr<void>(hw_frame, [](void *ptr) {
                AVFrame *f = static_cast<AVFrame *>(ptr);
                av_frame_free(&f);
            });
            video_frame->release_callback_ptr = pipeline_release_callback_ptr_;

            --pipeline_resource_count_;

            {
                std::lock_guard<std::recursive_mutex> lock(listener_mutex_);
                if (listener_ptr_)
                    listener_ptr_->OnNotifyVideoFrame(video_frame);
            }
            continue;
        }

        AVFrame *cpu_frame = frame;
        AVFrame *transfer_frame = nullptr;

        // 如果是 GPU 解码帧，但没有hw_frames_ctx_， 需要从显存拷贝到内存
        if (frame->format == AV_PIX_FMT_CUDA) {
            transfer_frame = av_frame_alloc();
            if (!transfer_frame) {
                av_frame_free(&frame);
                return;
            }
            if (av_hwframe_transfer_data(transfer_frame, frame, 0) < 0) {
                LOGE(kVideoDecoderTag, "Failed to transfer CUDA frame to CPU.");
                av_frame_free(&transfer_frame);
                av_frame_free(&frame);
                return;
            }
            av_frame_copy_props(transfer_frame, frame);
            cpu_frame = transfer_frame;
        }

        // cpu解码
        if (!sws_ctx_ptr) {
            sws_ctx_ptr =
                sws_getContext(cpu_frame->width, cpu_frame->height, (AVPixelFormat)cpu_frame->format, cpu_frame->width,
                               cpu_frame->height, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr);
        }
        AVFrame *rgb_frame = av_frame_alloc();

        int num_bytes = av_image_get_buffer_size(AV_PIX_FMT_RGBA, cpu_frame->width, cpu_frame->height, 1);
        std::shared_ptr<uint8_t> buffer(new uint8_t[num_bytes], std::default_delete<uint8_t[]>());
        av_image_fill_arrays(rgb_frame->data, rgb_frame->linesize, buffer.get(), AV_PIX_FMT_RGBA, cpu_frame->width,
                             cpu_frame->height, 1);

        sws_scale(sws_ctx_ptr, cpu_frame->data, cpu_frame->linesize, 0, cpu_frame->height, rgb_frame->data,
                  rgb_frame->linesize);

        auto video_frame = std::make_shared<VideoFrameData>();
        video_frame->width = cpu_frame->width;
        video_frame->height = cpu_frame->height;
        video_frame->data_ptr = std::move(buffer);
        video_frame->pts = cpu_frame->pts;
        video_frame->duration = cpu_frame->pkt_duration;
        video_frame->timebase_num = time_base_.num;
        video_frame->timebase_den = time_base_.den;
        video_frame->release_callback_ptr = pipeline_release_callback_ptr_;

        av_frame_free(&rgb_frame);

        --pipeline_resource_count_;
        {
            std::lock_guard<std::recursive_mutex> lock(listener_mutex_);
            if (listener_ptr_)
                listener_ptr_->OnNotifyVideoFrame(video_frame);
        }
    }

    av_frame_free(&frame);
    if (packet->flags & AVFrameFlag::kEOS) {
        auto end = std::make_shared<VideoFrameData>();
        end->flags = AVFrameFlag::kEOS;
        std::lock_guard<std::recursive_mutex> listener_lock(listener_mutex_);
        if (listener_ptr_) listener_ptr_->OnNotifyVideoFrame(end);
    }
}

void VideoDecoder::Impl::ReleaseVideoPipelineResource() {
    ++pipeline_resource_count_;
    sync_notify_.Notify();
}

void VideoDecoder::Impl::CleanupContext() {
    if (codec_ctx_ptr_)
        avcodec_free_context(&codec_ctx_ptr_);
    if (gpu_ctx_ptr_)
        av_buffer_unref(&gpu_ctx_ptr_);
    if (sws_ctx_ptr)
        sws_freeContext(sws_ctx_ptr);
    sws_ctx_ptr = nullptr;
}

void VideoDecoder::Impl::SetUseGpu(bool useGpu) { is_use_gpu_ = useGpu; }

bool VideoDecoder::Impl::IsUsingGpu() { return is_gpu_decoder_; }

VideoDecoder::VideoDecoder() : impl_ptr_(std::make_unique<Impl>()) {}

VideoDecoder::~VideoDecoder() = default;

void VideoDecoder::SetListener(Listener *listener) { impl_ptr_->SetListener(listener); }

void VideoDecoder::SetStream(AVStream *stream) { impl_ptr_->SetStream(stream); }

void VideoDecoder::Decode(std::shared_ptr<AVPacketData> packet) { impl_ptr_->Decode(std::move(packet)); }

void VideoDecoder::Start() { impl_ptr_->Start(); }

void VideoDecoder::Pause() { impl_ptr_->Pause(); }

void VideoDecoder::Stop() { impl_ptr_->Stop(); }

int VideoDecoder::GetVideoWidth() { return impl_ptr_->GetVideoWidth(); }

int VideoDecoder::GetVideoHeight() { return impl_ptr_->GetVideoHeight(); }

void VideoDecoder::SetUseGpu(bool useGpu) { impl_ptr_->SetUseGpu(useGpu); }

bool VideoDecoder::IsUsingGpu() { return impl_ptr_->IsUsingGpu(); }

}; // namespace AV
