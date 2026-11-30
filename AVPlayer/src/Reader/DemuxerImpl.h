#pragma once

#include <atomic>
#include <mutex>
#include <condition_variable>
#include <thread>

#include "Interface/DeMuxer.h"
#include "Core/SyncNotify.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}


namespace AV {

class DeMuxerImpl : public DeMuxer {
public:
    DeMuxerImpl();
    ~DeMuxerImpl() override;

    void SetListener(DeMuxer::Listener* listener) override;

    bool Open(const std::string& url) override;
    void Start() override;
    void Pause() override;
    void SeekTo(float progress) override;
    void Stop() override;

    float GetDuration() override;

private:
    void WorkTask();
    void ProcessSeek();
    bool ReadAndSendPacket();

    void ReleaseAudioPipelineResource();
    void ReleaseVideoPipelineResource();

    static constexpr int kPacketResourceCount = 24;

    struct StreamInfo {
        int stream_index{-1};
        std::atomic<int> pipeline_resource_count{kPacketResourceCount};
        std::shared_ptr<std::function<void()>> pipeline_release_callback_ptr;
    };

private:
    DeMuxer::Listener* listener_ptr_{nullptr};
    std::mutex listener_mutex_;

    std::shared_ptr<std::thread> work_thread_ptr_;
    std::atomic<bool> is_pause_{true};
    std::atomic<bool> is_abort_{false};
    std::atomic<bool> is_seek_{false};
    SyncNotify sync_notify_;

    AVFormatContext* format_ctx_ptr_{nullptr};
    std::mutex format_mutex_;
    StreamInfo audio_stream_;
    StreamInfo video_stream_;

    float seek_progress_{-1.0f};

};

};