#pragma once

#include "Define/VideoFrameData.h"
#include "GLContext.h"
#include "VideoFilter.h"

namespace AV {

class TaskPool;

struct VideoPipeline {
    struct Listener {
        virtual void OnVideoPipelineNotifyVideoFrame(std::shared_ptr<VideoFrameData>) = 0;
        virtual void OnVideoPipelineNotifyFinished() = 0;
        virtual ~Listener() = default;
    };

    virtual std::shared_ptr<VideoFilter> AddVideoFilter(VideoFilterType type) = 0;
    virtual void RemoveVideoFilter(VideoFilterType type) = 0;

    virtual void SetListener(Listener* listener) = 0;
    virtual void SetTaskPool(std::shared_ptr<TaskPool> taskPool) = 0;
    virtual void NotifyVideoFrame(std::shared_ptr<VideoFrameData> videoFrame) = 0;
    virtual void NotifyVideoFinished() = 0;
    virtual void Start() = 0;   ///< 启动（或重启）渲染线程，支持连续播放
    virtual void Stop() = 0;
    virtual ~VideoPipeline() = default;

    static VideoPipeline* Create(std::shared_ptr<GLContext> glContext);
};

};
