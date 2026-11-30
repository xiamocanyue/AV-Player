#pragma once 

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <list>
#include <mutex>
#include <optional>
#include <thread>

#include "Define/AudioSampleData.h"
#include "Define/VideoFrameData.h"
#include "GLContext.h"

namespace AV {

class AVSynchronizer {
public:
    using MasterClockProvider = std::function<std::optional<double>()>;

    struct Listener {
        virtual void OnAVSynchronizerNotifyAudioSamples(std::shared_ptr<AudioSampleData>) = 0;
        virtual void OnAVSynchronizerNotifyVideoFrame(std::shared_ptr<VideoFrameData>) = 0;
        virtual void OnAVSynchronizerNotifyAudioFinished() = 0;
        virtual void OnAVSynchronizerNotifyVideoFinished() = 0;
        virtual ~Listener() = default;
    };

    explicit AVSynchronizer(std::shared_ptr<GLContext> glContext);
    ~AVSynchronizer();

    void SetListener(Listener* listener);
    void SetMasterClockProvider(MasterClockProvider provider);
    void Start();
    void Pause();
    void Resume();
    void Stop();
    void Reset();

    void NotifyAudioSamples(std::shared_ptr<AudioSampleData> audioSamples);
    void NotifyVideoFrame(std::shared_ptr<VideoFrameData> videoFrame);

    void NotifyAudioFinished();
    void NotifyVideoFinished();

private:
    void WorkTask();
    void ProcessAudioQueue();
    void ProcessVideoQueue();
    std::optional<double> GetMasterClockSec(double candidateVideoPts);
    void ResetInternalStateLocked();

private:
    struct StreamInfo {
        double current_time_stamp{0.0};
        bool is_finish{false};
        void Reset() {
            current_time_stamp = 0.0;
            is_finish = false;
        }
    };

    static constexpr int kVideoTickMs = 16;                // ~60Hz 固定视频调度节拍
    static constexpr double kEarlyThresholdSec = 0.008;    // 早到 > 8ms（半个节拍）继续等待
    static constexpr double kLateDropThresholdSec = 0.040; // 落后 > 40ms 且有后续帧时丢帧追赶
    static constexpr int kMaxConsecutiveDrops = 5;         // 连续丢帧上限，防止高负载画面完全冻结
    static constexpr int kAudioClockGraceMs = 200;         // 等待音频硬件锚定的最大宽限时间

    std::mutex m_mutex;
    std::condition_variable queue_cv_;
    std::list<std::shared_ptr<AudioSampleData>> audio_sample_queue_;
    std::list<std::shared_ptr<VideoFrameData>> video_frame_queue_;

    StreamInfo audio_stream_info_;
    StreamInfo video_stream_info_;

    bool is_have_audio_{false};
    std::chrono::steady_clock::time_point first_audio_notify_time_{};

    // 主时钟查询回调（通常由 AudioSpeaker::GetClockSec 提供）
    MasterClockProvider clock_provider_;
    std::mutex clock_provider_mutex_;

    // 无音频流 / 音频已结束 / 设备无声时的单调降级时钟
    bool has_last_master_clock_{false};
    double last_master_clock_sec_{0.0};
    bool fallback_clock_anchored_{false};
    double fallback_base_pts_sec_{0.0};
    std::chrono::steady_clock::time_point fallback_anchor_wall_{};

    int consecutive_video_drops_{0};

    Listener* listener_ptr_{nullptr};
    std::mutex listener_mutex_;

    std::thread sync_thread_;
    std::atomic<bool> is_abort_{false};
    std::atomic<bool> is_reset_{false};
    std::atomic<bool> is_paused_{false};
};

};