#include "VideoPipelineImpl.h"

#include "Log.h"
#include "Utils/GLUtils.h"

extern "C" {
#include <libavutil/imgutils.h>  // av_image_get_buffer_size
#include <libavutil/hwcontext.h> // av_hwframe_transfer_data
#include <libswscale/swscale.h>
}

static const char* kVideoPipelineImplTag = "VideoPipelineImpl";

namespace AV {

namespace {
void EnsureFBO(unsigned int& fbo) {
    if (fbo != 0) return;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    LOGI(kVideoPipelineImplTag, "VideoPipelineImpl FBO created: %u", fbo);
}
}

VideoPipeline* VideoPipeline::Create(std::shared_ptr<GLContext> glContext) {
    return new VideoPipelineImpl(glContext);
}

VideoPipelineImpl::VideoPipelineImpl(std::shared_ptr<GLContext> glContext) : gl_ctx_shared_ptr_(glContext) {
    Start();
}

VideoPipelineImpl::~VideoPipelineImpl() {
    Stop();
}

void VideoPipelineImpl::SetListener(Listener* listener) {
    std::lock_guard<std::mutex> lock(listener_mutex_);
    listener_ptr_ = listener;
}

void VideoPipelineImpl::SetTaskPool(std::shared_ptr<TaskPool> taskPool) {
    std::lock_guard<std::mutex> lock(task_pool_mutex_);
    fallback_task_pool_ = taskPool;
    if (texture_pool_) {
        texture_pool_->SetFallbackTaskPool(fallback_task_pool_);
    }
}

std::shared_ptr<VideoFilter> VideoPipelineImpl::AddVideoFilter(VideoFilterType type) {
    std::lock_guard<std::mutex> lock(video_filter_mutex_);
    // 如果已经存在相同类型的滤镜，则不再添加
    for (auto& filter : video_filter_queue_) {
        if (filter->GetType() == type) return filter;
    }

    auto filter = std::shared_ptr<VideoFilterImpl>(VideoFilterImpl::Create(type));
    if (filter) video_filter_queue_.push_back(filter);
    return filter;
}

void VideoPipelineImpl::RemoveVideoFilter(VideoFilterType type) {
    std::lock_guard<std::mutex> lock(video_filter_mutex_);
    for (auto it = video_filter_queue_.begin(); it != video_filter_queue_.end(); ++it) {
        if ((*it)->GetType() == type) {
            remove_video_filter_queue_.push_back(*it);
            it = video_filter_queue_.erase(it);
            break;
        }
    }
}

void VideoPipelineImpl::NotifyVideoFrame(std::shared_ptr<VideoFrameData> videoFrame) {
    std::lock_guard<std::mutex> lock(queue_mutex_);
    video_frame_queue_.push_back(videoFrame);
    queue_cv_.notify_one();
}

void VideoPipelineImpl::NotifyVideoFinished() {
    std::lock_guard<std::mutex> lock(listener_mutex_);
    if (listener_ptr_) listener_ptr_->OnVideoPipelineNotifyFinished();
}

void VideoPipelineImpl::Stop() {
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        is_abort_ = true;
        queue_cv_.notify_all();
    }
    if (work_thread_ && work_thread_->joinable()) work_thread_->join();
    work_thread_.reset();
}

void VideoPipelineImpl::Start() {
    std::lock_guard<std::mutex> lock(queue_mutex_);
    // 若线程已在运行则无需重启
    if (work_thread_ && work_thread_->joinable()) return;
    is_abort_ = false;
    video_frame_queue_.clear();
    work_thread_ = std::make_shared<std::thread>(&VideoPipelineImpl::WorkTask, this);
}

void VideoPipelineImpl::PrepareTempTexture(int width, int height) {
    if (temp_texture_.id == 0) {
        glGenTextures(1, &temp_texture_.id);
        glBindTexture(GL_TEXTURE_2D, temp_texture_.id);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, 0);
        temp_texture_.width = width;
        temp_texture_.height = height;
    } else if (temp_texture_.width != width || temp_texture_.height != height) {
        glBindTexture(GL_TEXTURE_2D, temp_texture_.id);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glBindTexture(GL_TEXTURE_2D, 0);
        temp_texture_.width = width;
        temp_texture_.height = height;
    }
}

bool VideoPipelineImpl::ConvertHardwareFrameToGpu(std::shared_ptr<VideoFrameData> frame) {
    if (!cuda_render_ptr_) cuda_render_ptr_ = std::make_unique<CudaFrameRender>();
    if (frame->texture_id == 0) return false;

    // 直接复用纹理池分配的 RGBA 纹理，无需每帧 glGenTextures / glDeleteTextures
    return cuda_render_ptr_->RenderHardwareFrame(frame->hardware_frame.get(), frame->texture_id,
                                                 static_cast<int>(frame->width), static_cast<int>(frame->height));
}

void VideoPipelineImpl::ConvertHardwareFrameToCpu(std::shared_ptr<VideoFrameData> frame) {
    auto* hwFrame = static_cast<AVFrame*>(frame->hardware_frame.get());
    AVFrame* swFrame = av_frame_alloc();
    if (!swFrame) return;

    if (av_hwframe_transfer_data(swFrame, hwFrame, 0) < 0) {
        LOGE(kVideoPipelineImplTag, "Failed to transfer hardware frame to CPU, frame dropped");
        av_frame_free(&swFrame);
        return;
    }

    const int format = swFrame->format;
    if (!sws_ctx_ || sws_width_ != swFrame->width || sws_height_ != swFrame->height || sws_format_ != format) {
        if (sws_ctx_) sws_freeContext(sws_ctx_);
        sws_ctx_ = sws_getContext(swFrame->width, swFrame->height, static_cast<AVPixelFormat>(format),
                                  swFrame->width, swFrame->height, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr,
                                  nullptr, nullptr);
        sws_width_ = swFrame->width;
        sws_height_ = swFrame->height;
        sws_format_ = format;
    }
    if (!sws_ctx_) {
        av_frame_free(&swFrame);
        return;
    }
    const int numBytes = av_image_get_buffer_size(AV_PIX_FMT_RGBA, swFrame->width, swFrame->height, 1);
    std::shared_ptr<uint8_t> buffer(new uint8_t[numBytes], std::default_delete<uint8_t[]>());

    uint8_t* dstData[4] = {buffer.get(), nullptr, nullptr, nullptr};
    int dstLinesize[4] = {swFrame->width * 4, 0, 0, 0};
    sws_scale(sws_ctx_, swFrame->data, swFrame->linesize, 0, swFrame->height, dstData, dstLinesize);

    frame->width = swFrame->width;
    frame->height = swFrame->height;
    frame->data_ptr = std::move(buffer);
    av_frame_free(&swFrame);
}

void VideoPipelineImpl::PrepareVideoFrame(std::shared_ptr<VideoFrameData> frame) {
    if (!frame || frame->width == 0 || frame->height == 0 || !texture_pool_) return;

    // 1. 从纹理池复用（或按需创建）RGBA8 纹理，内部已对旧 read_fence 执行 GPU 侧 glWaitSync
    auto slot = texture_pool_->Acquire(static_cast<int>(frame->width), static_cast<int>(frame->height));
    frame->texture_slot = slot;
    frame->texture_id = slot->texture_id;

    // 2. GPU 硬件帧：优先走 CUDA-GL 零拷贝直接渲染到池化纹理，失败则回退 CPU 路径
    bool uploaded = false;
    if (frame->IsHardwareFrame()) {
        uploaded = ConvertHardwareFrameToGpu(frame);
        if (!uploaded) {
            ConvertHardwareFrameToCpu(frame);
            if (static_cast<int>(frame->width) != slot->width || static_cast<int>(frame->height) != slot->height) {
                slot = texture_pool_->Acquire(static_cast<int>(frame->width), static_cast<int>(frame->height));
                frame->texture_slot = slot;
                frame->texture_id = slot->texture_id;
            }
        }
    }

    // 3. CPU 路径（或回退路径）：复用纹理显存，使用 glTexSubImage2D 原地上传像素
    if (!uploaded) {
        if (!frame->data_ptr) {
            frame->texture_slot.reset();
            frame->texture_id = 0;
            return;
        }
        glBindTexture(GL_TEXTURE_2D, frame->texture_id);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, static_cast<int>(frame->width), static_cast<int>(frame->height),
                        GL_RGBA, GL_UNSIGNED_BYTE, frame->data_ptr.get());
        glBindTexture(GL_TEXTURE_2D, 0);
    }

    // 4. 准备辅助纹理并执行垂直翻转（Ping-Pong 交换底层纹理 ID，保持池化所有权不变）
    PrepareTempTexture(static_cast<int>(frame->width), static_cast<int>(frame->height));
    if (!m_flipVerticalFilter) {
        m_flipVerticalFilter = std::shared_ptr<VideoFilterImpl>(VideoFilterImpl::Create(VideoFilterType::kFlipVertical));
    }
    if (m_flipVerticalFilter && m_flipVerticalFilter->Render(frame, temp_texture_.id)) {
        std::swap(frame->texture_slot->texture_id, temp_texture_.id);
        frame->texture_id = frame->texture_slot->texture_id;
    }
}

void VideoPipelineImpl::RenderVideoFilter(std::shared_ptr<VideoFrameData> frame) {
    if (!frame || !frame->texture_slot || frame->texture_id == 0) return;

    PrepareTempTexture(static_cast<int>(frame->width), static_cast<int>(frame->height));

    std::lock_guard<std::mutex> lock(video_filter_mutex_);
    remove_video_filter_queue_.clear();
    if (video_filter_queue_.empty()) return;

    auto inputTexture = frame->texture_id;
    auto outputTexture = temp_texture_.id;

    for (auto& filter : video_filter_queue_) {
        if (auto* filterImpl = dynamic_cast<VideoFilterImpl*>(filter.get())) {
            frame->texture_id = inputTexture;
            if (filterImpl->Render(frame, outputTexture)) {
                std::swap(inputTexture, outputTexture);
            }
        }
    }

    // 循环结束后，inputTexture 指向最新渲染结果，outputTexture 归还为可复用临时纹理
    frame->texture_slot->texture_id = inputTexture;
    frame->texture_id = inputTexture;
    temp_texture_.id = outputTexture;
}

void VideoPipelineImpl::WorkTask() {
    if (!gl_ctx_shared_ptr_->Initialize()) {
        LOGE(kVideoPipelineImplTag, "Failed to initialize GL context on pipeline thread, video rendering disabled");
        return;
    }

    unsigned int fbo{0};

    // 在渲染线程绑定 Qt 的 OpenGL 上下文，随后创建 FBO 与纹理池
    gl_ctx_shared_ptr_->MakeCurrent();
    EnsureFBO(fbo);

    {
        std::lock_guard<std::mutex> lock(task_pool_mutex_);
        texture_pool_ = std::make_unique<GLTexturePool>(fallback_task_pool_, 8);
    }

    while (true) {
        std::shared_ptr<VideoFrameData> frame;
        {
            std::unique_lock<std::mutex> lock(queue_mutex_);
            queue_cv_.wait(lock, [this] { return is_abort_ || !video_frame_queue_.empty(); });
            if (is_abort_) break;
            frame = video_frame_queue_.front();
            video_frame_queue_.pop_front();
        }

        if (frame) {
            PrepareVideoFrame(frame);
            RenderVideoFilter(frame);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);

            // 使用 GLsync（glFenceSync + glFlush）替代 glFinish() 硬同步：
            // 不阻塞当前 CPU 线程，由下游共享上下文（VideoDisplay / VideoEncoder）在 GPU 侧 glWaitSync
            if (frame->texture_slot) {
                frame->texture_slot->MarkWriteComplete();
            }

            std::lock_guard<std::mutex> lock(listener_mutex_);
            if (listener_ptr_) listener_ptr_->OnVideoPipelineNotifyVideoFrame(frame);
        }
    }

    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        video_frame_queue_.clear();
    }

    if (temp_texture_.id != 0) {
        glDeleteTextures(1, &temp_texture_.id);
        temp_texture_.id = 0;
        temp_texture_.width = 0;
        temp_texture_.height = 0;
    }

    {
        std::lock_guard<std::mutex> lock(video_filter_mutex_);
        remove_video_filter_queue_.clear();
        m_flipVerticalFilter.reset();
    }

    // 销毁纹理池中所有空闲纹理与 Fence（仍在外部持有的帧析构时将自动投递到 TaskPool 销毁）
    if (texture_pool_) {
        texture_pool_->DestroyAllOnGLThread();
        std::lock_guard<std::mutex> lock(task_pool_mutex_);
        texture_pool_.reset();
    }

    if (fbo != 0) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDeleteFramebuffers(1, &fbo);
    }

    // GPU 零拷贝与回退路径资源必须在 GL 线程释放
    if (cuda_render_ptr_) {
        cuda_render_ptr_->Release();
        cuda_render_ptr_.reset();
    }
    if (sws_ctx_) {
        sws_freeContext(sws_ctx_);
        sws_ctx_ = nullptr;
    }

    gl_ctx_shared_ptr_->DoneCurrent();
    gl_ctx_shared_ptr_->Destroy();
}

};
