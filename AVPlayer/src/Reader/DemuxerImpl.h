#pragma once

#include <atomic>
#include <chrono>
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

    bool Open(const std::string& url, std::shared_ptr<HlsRequest> hls = {}) override;
    void Start() override;
    void Pause() override;
    void SeekTo(float progress) override;
    void Stop() override;

    float GetDuration() override;

private:
    void WorkTask();
    void ProcessSeek(float progress);
    static int Interrupt(void* opaque);
    void ResetDeadline(int seconds);
    bool Retry(const char* stage, int error);
    static int OpenUrl(AVFormatContext* ctx, AVIOContext** pb, const char* url, int flags, AVDictionary** options);
    bool OpenHls(const std::string& url);
    bool SeekHls();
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
    std::atomic<float> seek_progress_{-1.0f};
    SyncNotify sync_notify_;

    AVFormatContext* format_ctx_ptr_{nullptr};
    std::mutex format_mutex_;
    StreamInfo audio_stream_;
    StreamInfo video_stream_;

    int64_t first_dts_us_{AV_NOPTS_VALUE};
    int64_t seek_target_us_{AV_NOPTS_VALUE};
    int64_t preroll_us_{0};
    std::atomic<float> duration_{0.0f};
    std::shared_ptr<HlsRequest> hls_;
    std::chrono::steady_clock::time_point deadline_;
    decltype(AVFormatContext::io_open) io_open_{nullptr};
    int io_error_{0};

};

};