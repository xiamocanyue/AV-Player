#pragma once
#include <memory>

#include "GLContext.h"
#include "HlsRequest.h"
#include "VideoFilter.h"

namespace AV {

struct VideoDisplay;

struct PlaybackListener {
    virtual void NotifyPlaybackStarted() = 0;
    virtual void NotifyPlaybackTimeChanged(float timeStamp, float duration) = 0;
    virtual void NotifyPlaybackPaused() = 0;
    virtual void NotifyPlaybackEOF() = 0;

    virtual ~PlaybackListener() = default;
};

struct Player {
    virtual void AttachDisplayView(std::shared_ptr<VideoDisplay> displayView) = 0;
    virtual void DetachDisplayView(std::shared_ptr<VideoDisplay> displayView) = 0;

    virtual void SetPlaybackListener(std::shared_ptr<PlaybackListener> listener) = 0;

    virtual bool Open(std::string &filePath, std::shared_ptr<HlsRequest> hls = {}) = 0;
    virtual void Play() = 0;
    virtual void Pause() = 0;
    virtual void Stop() = 0;
    virtual void SeekTo(float progress) = 0;
    virtual bool IsPlaying() = 0;

    virtual std::shared_ptr<VideoFilter> AddVideoFilter(VideoFilterType type) = 0;
    virtual void RemoveVideoFilter(VideoFilterType type) = 0;

    virtual bool StartRecording(const std::string &outputFilePath, int flags) = 0;
    virtual void StopRecording() = 0;
    virtual bool IsRecording() = 0;

    // 设置是否使用 GPU 编解码（默认 false，即 CPU 编解码）
    // 注意：切换后需重新 Open 视频 / 重新开始录制才会生效
    virtual void SetUseGpu(bool useGpu) = 0;
    virtual bool IsUsingGpu() = 0;

    virtual ~Player() = default;

    static Player *Create(std::shared_ptr<GLContext> glContext);
};

} ;

