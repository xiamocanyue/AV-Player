#pragma once

#include <condition_variable>
#include <list>
#include <memory>
#include <mutex>
#include <thread>

#include "Interface/VideoPipeline.h"
#include "Utils/CudaFrameRender.h"
#include "Utils/GLTexturePool.h"
#include "VideoFilter/VideoFilterImpl.h"

struct SwsContext;

namespace AV {

class VideoPipelineImpl : public VideoPipeline {
public:
    explicit VideoPipelineImpl(std::shared_ptr<GLContext> glContext);
    ~VideoPipelineImpl() override;

    std::shared_ptr<VideoFilter> AddVideoFilter(VideoFilterType type) override;
    void RemoveVideoFilter(VideoFilterType type) override;

    void SetListener(Listener* listener) override;
    void SetTaskPool(std::shared_ptr<TaskPool> taskPool) override;
    void NotifyVideoFrame(std::shared_ptr<VideoFrameData> videoFrame) override;
    void NotifyVideoFinished() override;
    void Start() override;
    void Stop() override;

private:
    void PrepareVideoFrame(std::shared_ptr<VideoFrameData> videoFrame);
    void PrepareTempTexture(int width, int height);
    void RenderVideoFilter(std::shared_ptr<VideoFrameData> videoFrame);

    /** GPU 零拷贝路径：CUDA 硬件帧直接经 CUDA-GL 互操作转成 RGBA 纹理。 */
    bool ConvertHardwareFrameToGpu(std::shared_ptr<VideoFrameData> videoFrame);
    /** 互操作不可用时的回退：GPU→CPU 传输后做 CPU 颜色转换（保持原有 CPU 逻辑可用）。 */
    void ConvertHardwareFrameToCpu(std::shared_ptr<VideoFrameData> videoFrame);

    void WorkTask();

private:
    struct TextureInfo {
        unsigned int id{0};
        int width{0};
        int height{0};
    };

    std::shared_ptr<GLContext> gl_ctx_shared_ptr_;
    std::weak_ptr<TaskPool> fallback_task_pool_;
    std::mutex task_pool_mutex_;

    VideoPipeline::Listener* listener_ptr_{nullptr};
    std::mutex listener_mutex_;

    std::list<std::shared_ptr<VideoFrameData>> video_frame_queue_;
    std::mutex queue_mutex_;

    std::shared_ptr<VideoFilterImpl> m_flipVerticalFilter;  // 垂直翻转滤镜

    std::list<std::shared_ptr<VideoFilter>> video_filter_queue_;
    std::list<std::shared_ptr<VideoFilter>> remove_video_filter_queue_;
    std::mutex video_filter_mutex_;
    TextureInfo temp_texture_;
    std::unique_ptr<GLTexturePool> texture_pool_;

    // GPU 零拷贝：CUDA 硬件帧 → GL 纹理（仅 GL 线程使用）
    std::unique_ptr<CudaFrameRender> cuda_render_ptr_;

    // 回退路径的 CPU 颜色转换上下文
    SwsContext* sws_ctx_{nullptr};
    int sws_width_{0};
    int sws_height_{0};
    int sws_format_{-1};

    std::condition_variable queue_cv_;
    std::shared_ptr<std::thread> work_thread_;
    bool is_abort_{false};
};

};
