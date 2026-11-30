#include "VideoEncoder.h"

#include <atomic>
#include <condition_variable>
#include <list>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

#include "Define/FileWriterParameter.h"
#include "Define/AVPacketData.h"
#include "Define/VideoFrameData.h"
#include "GLContext.h"
#include "Log.h"
#include "Utils/GLTexturePool.h"
#include "Utils/GLTexturePool.h"
#include "Utils/GLUtils.h"
#include "VideoFilter/VideoFilterImpl.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}

namespace AV {

static const char* kVideoEncoderTag = "VideoEncoder";

struct VideoEncoder::Impl {
    explicit Impl(std::shared_ptr<GLContext> glContext);
    ~Impl();
    void SetListener(Listener* listener);
    bool Configure(FileWriterParameter& parameters, int flags);
    void NotifyVideoFrame(std::shared_ptr<VideoFrameData> videoFrame);
    void SetUseGpu(bool useGpu);

private:
    void ThreadLoop();
    void StopThread();
    void FlipVideoFrame(std::shared_ptr<VideoFrameData> videoFrame);
    void ConvertTextureToFrame(unsigned int textureId, int width, int height);
    void PrepareAndEncodeVideoFrame(std::shared_ptr<VideoFrameData> videoFrame);
    void EncodeVideoFrame(const AVFrame* frame);

    std::shared_ptr<GLContext> gl_ctx_shared_ptr_;

    Listener* listener_ptr_{nullptr};
    std::mutex listener_mutex_;

    // AVPacket 队列
    std::list<std::shared_ptr<VideoFrameData>> video_frame_queue_;
    std::condition_variable queue_cv_;
    std::mutex queue_mutex_;

    std::thread work_thread_;
    std::atomic<bool> is_abort_{false};

    std::shared_ptr<VideoFilterImpl> flip_vertical_filter_;  // 垂直翻转滤镜
    unsigned int texture_id_{0};
    bool is_use_gpu_{false};  // 是否使用 GPU 编码（默认 false）

    AVCodecContext* encode_ctx_{nullptr};
    SwsContext* sws_ctx_{nullptr};
    AVFrame* av_frame_{nullptr};
    AVPacket* av_packet_{nullptr};
    std::vector<uint8_t> rgba_data_;
};

VideoEncoder::Impl::Impl(std::shared_ptr<GLContext> glContext) {
    gl_ctx_shared_ptr_ = std::make_shared<GLContext>(glContext->GetSharedGLContext());
    work_thread_ = std::thread(&Impl::ThreadLoop, this);
}

VideoEncoder::Impl::~Impl() {
    StopThread();
    if (sws_ctx_) sws_freeContext(sws_ctx_);
    if (av_frame_) av_frame_free(&av_frame_);
    if (av_packet_) av_packet_free(&av_packet_);
    if (encode_ctx_) avcodec_free_context(&encode_ctx_);
}

void VideoEncoder::Impl::SetListener(Listener* listener) {
    std::lock_guard<std::mutex> lock(listener_mutex_);
    listener_ptr_ = listener;
}

bool VideoEncoder::Impl::Configure(FileWriterParameter& parameters, int flags) {
    // 根据开关选择编码器：GPU（NVIDIA NVENC）或 CPU 软件编码
    const AVCodec* codec = nullptr;
    bool isGpuEncoder = false;
    if (is_use_gpu_) {
        codec = avcodec_find_encoder_by_name("h264_nvenc");
        if (codec) {
            isGpuEncoder = true;
            LOGI(kVideoEncoderTag, "Using GPU encoder: h264_nvenc");
        } else {
            LOGW(kVideoEncoderTag, "GPU encoder (h264_nvenc) not found, fallback to CPU");
        }
    }
    if (!codec) {
        codec = avcodec_find_encoder(AV_CODEC_ID_H264);
        if (codec) LOGI(kVideoEncoderTag, "Using CPU encoder: h264 (libx264)");
    }
    if (!codec) {
        LOGE(kVideoEncoderTag, "Codec not found");
        return false;
    }

    encode_ctx_ = avcodec_alloc_context3(codec);
    if (!encode_ctx_) {
        LOGE(kVideoEncoderTag, "Could not allocate video codec context");
        return false;
    }

    encode_ctx_->bit_rate = parameters.width * parameters.height * 4;
    encode_ctx_->width = parameters.width;
    encode_ctx_->height = parameters.height;
    encode_ctx_->time_base = {1, parameters.fps};
    encode_ctx_->framerate = {parameters.fps, 1};
    encode_ctx_->gop_size = 30;
    encode_ctx_->max_b_frames = 1;
    encode_ctx_->pix_fmt = AV_PIX_FMT_YUV420P;

    // NVENC 专属参数：preset 控制速度/质量权衡，fast 是较快的预设
    if (isGpuEncoder) {
        av_opt_set(encode_ctx_->priv_data, "preset", "fast", 0);
        av_opt_set(encode_ctx_->priv_data, "rc", "vbr", 0);
    }

    if (avcodec_open2(encode_ctx_, codec, nullptr) < 0) {
        LOGE(kVideoEncoderTag, "Could not open codec");
        return false;
    }

    av_frame_ = av_frame_alloc();
    if (!av_frame_) {
        LOGE(kVideoEncoderTag, "Could not allocate video frame");
        return false;
    }
    av_frame_->format = encode_ctx_->pix_fmt;
    av_frame_->width = encode_ctx_->width;
    av_frame_->height = encode_ctx_->height;
    av_frame_->pts = 0;

    auto ret = av_frame_get_buffer(av_frame_, 1);
    if (ret < 0) {
        LOGE(kVideoEncoderTag, "av_frame_get_buffer failed!");
        if (av_frame_) av_frame_free(&av_frame_);
        return false;
    }

    av_packet_ = av_packet_alloc();
    if (!av_packet_) {
        LOGE(kVideoEncoderTag, "Could not allocate AVPacket");
        return false;
    }

    return true;
}

void VideoEncoder::Impl::NotifyVideoFrame(std::shared_ptr<VideoFrameData> videoFrame) {
    if (!videoFrame) return;
    std::lock_guard<std::mutex> lock(queue_mutex_);
    video_frame_queue_.push_back(videoFrame);
    queue_cv_.notify_all();
}

void VideoEncoder::Impl::ThreadLoop() {
    gl_ctx_shared_ptr_->Initialize();
    gl_ctx_shared_ptr_->MakeCurrent();

    unsigned int fbo{0};
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);

    for (;;) {
        {
            std::unique_lock<std::mutex> lock(queue_mutex_);
            queue_cv_.wait(lock, [this] { return is_abort_ || !video_frame_queue_.empty(); });
            if (is_abort_) break;
        }

        std::shared_ptr<VideoFrameData> videoFrame;
        {
            std::lock_guard<std::mutex> lock(queue_mutex_);
            if (video_frame_queue_.empty()) return;

            videoFrame = video_frame_queue_.front();
            video_frame_queue_.pop_front();
        }

        if (videoFrame) {
            auto isEndOfStream = videoFrame->flags & AVFrameFlag::kEOS;
            isEndOfStream ? EncodeVideoFrame(nullptr) : PrepareAndEncodeVideoFrame(videoFrame);
        }
    }

    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        video_frame_queue_.clear();
    }

    // 必须在 VideoEncoder 自己的 GL 上下文仍为 current 时释放滤镜（含 VAO/VBO/Program）与纹理，
    // 避免 ~VideoEncoder::Impl() 在 GUI 线程析构 flip_vertical_filter_ 时误删 QOpenGLWidget 上下文的同号 VAO(id=1) 导致永久黑屏。
    flip_vertical_filter_.reset();
    if (texture_id_ != 0) {
        glDeleteTextures(1, &texture_id_);
        texture_id_ = 0;
    }

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fbo);

    // 退出前等待编码上下文所有 GPU 命令完成，确保跨上下文 encoder_read_fence 已全部 signaled
    glFinish();

    gl_ctx_shared_ptr_->DoneCurrent();
    gl_ctx_shared_ptr_->Destroy();
}

void VideoEncoder::Impl::StopThread() {
    is_abort_ = true;
    queue_cv_.notify_all();
    if (work_thread_.joinable()) work_thread_.join();
}

void VideoEncoder::Impl::FlipVideoFrame(std::shared_ptr<VideoFrameData> videoFrame) {
    if (!texture_id_) {
        texture_id_ = GLUtils::GenerateTexture(encode_ctx_->width, encode_ctx_->height, GL_RGBA, GL_RGBA);
    }

    // 垂直翻转画面
    if (!flip_vertical_filter_) {
        flip_vertical_filter_ = std::shared_ptr<VideoFilterImpl>(VideoFilterImpl::Create(VideoFilterType::kFlipVertical));
    }
    if (flip_vertical_filter_) {
        if (videoFrame->texture_slot) {
            videoFrame->texture_slot->WaitWriteFence();
        }
        flip_vertical_filter_->Render(videoFrame, texture_id_);
        if (videoFrame->texture_slot) {
            videoFrame->texture_slot->MarkReadComplete(GLTextureConsumer::kEncoder);
        }
    }
}

void VideoEncoder::Impl::ConvertTextureToFrame(unsigned int textureId, int width, int height) {
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textureId, 0);

    // 确保缓冲区大小合适
    if (rgba_data_.size() != width * height * 4) rgba_data_.resize(width * height * 4);

    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba_data_.data());

    uint8_t* srcSlice[1] = {rgba_data_.data()};
    int srcStride[1] = {4 * width};

    if (!sws_ctx_) {
        sws_ctx_ = sws_getContext(width, height, AV_PIX_FMT_RGBA, encode_ctx_->width, encode_ctx_->height,
                                  AV_PIX_FMT_YUV420P, SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!sws_ctx_) {
            throw std::runtime_error("Could not reinitialize SwsContext with new dimensions");
        }
    }

    int result = sws_scale(sws_ctx_, srcSlice, srcStride, 0, height, av_frame_->data, av_frame_->linesize);
    if (result <= 0) throw std::runtime_error("sws_scale failed");
}

void VideoEncoder::Impl::PrepareAndEncodeVideoFrame(std::shared_ptr<VideoFrameData> videoFrame) {
    if (!av_frame_ || !av_packet_) return;

    FlipVideoFrame(videoFrame);

    ConvertTextureToFrame(texture_id_, encode_ctx_->width, encode_ctx_->height);
    ++av_frame_->pts;
    EncodeVideoFrame(av_frame_);
}

void VideoEncoder::Impl::EncodeVideoFrame(const AVFrame* avFrame) {
    int ret = avcodec_send_frame(encode_ctx_, avFrame);
    if (ret < 0) return;

    while (ret >= 0) {
        ret = avcodec_receive_packet(encode_ctx_, av_packet_);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
            return;
        } else if (ret < 0) {
            LOGE(kVideoEncoderTag, "Error encoding video frame: %d", ret);
            return;
        }

        auto avPacket = std::make_shared<AVPacketData>(av_packet_clone(av_packet_));
        avPacket->time_base = encode_ctx_->time_base;

        std::lock_guard<std::mutex> lock(listener_mutex_);
        if (listener_ptr_) listener_ptr_->OnVideoEncoderNotifyPacket(avPacket);

        av_packet_unref(av_packet_);
    }

    if (!avFrame) {
        std::lock_guard<std::mutex> lock(listener_mutex_);
        if (listener_ptr_) listener_ptr_->OnVideoEncoderNotifyFinished();
    }
}

void VideoEncoder::Impl::SetUseGpu(bool useGpu) { is_use_gpu_ = useGpu; }

VideoEncoder::VideoEncoder(std::shared_ptr<GLContext> glContext) : impl_ptr_(std::make_unique<Impl>(std::move(glContext))) {}

VideoEncoder::~VideoEncoder() = default;

void VideoEncoder::SetListener(Listener* listener) { impl_ptr_->SetListener(listener); }

bool VideoEncoder::Configure(FileWriterParameter& parameters, int flags) {
    return impl_ptr_->Configure(parameters, flags);
}

void VideoEncoder::NotifyVideoFrame(std::shared_ptr<VideoFrameData> videoFrame) {
    impl_ptr_->NotifyVideoFrame(std::move(videoFrame));
}

void VideoEncoder::SetUseGpu(bool useGpu) { impl_ptr_->SetUseGpu(useGpu); }

}  // namespace AV
