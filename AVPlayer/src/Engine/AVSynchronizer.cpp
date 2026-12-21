#include "AVSynchronizer.h"

#include <utility>

namespace AV {

AVSynchronizer::AVSynchronizer(std::shared_ptr<GLContext> glContext) {
    (void)glContext;
    Start();
}

AVSynchronizer::~AVSynchronizer() { Stop(); }

void AVSynchronizer::SetListener(Listener *listener) {
    std::lock_guard<std::mutex> lock(listener_mutex_);
    listener_ptr_ = listener;
}

void AVSynchronizer::SetMasterClockProvider(MasterClockProvider provider) {
    std::lock_guard<std::mutex> lock(clock_provider_mutex_);
    clock_provider_ = std::move(provider);
}

void AVSynchronizer::Start() {
    is_abort_ = false;
    is_paused_ = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        ResetInternalStateLocked();
    }
    sync_thread_ = std::thread(&AVSynchronizer::WorkTask, this);
}

void AVSynchronizer::Pause() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (is_paused_)
        return;
    if (fallback_clock_anchored_) {
        const double elapsed =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - fallback_anchor_wall_).count();
        last_master_clock_sec_ = fallback_base_pts_sec_ + elapsed;
        has_last_master_clock_ = true;
        fallback_clock_anchored_ = false;
    }
    is_paused_ = true;
    queue_cv_.notify_all();
}

void AVSynchronizer::Resume() {
    std::lock_guard<std::mutex> lock(m_mutex);
    is_paused_ = false;
    queue_cv_.notify_all();
}

void AVSynchronizer::Stop() {
    is_abort_ = true;
    queue_cv_.notify_all();
    if (sync_thread_.joinable())
        sync_thread_.join();
}

void AVSynchronizer::Reset() {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        is_reset_ = true;
    }
    queue_cv_.notify_all();
}

void AVSynchronizer::NotifyAudioSamples(std::shared_ptr<AudioSampleData> audioSamples) {
    if (!audioSamples)
        return;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (audioSamples->flags & AVFrameFlag::kFlush)
            audio_sample_queue_.clear();
        audio_sample_queue_.push_back(std::move(audioSamples));
    }
    queue_cv_.notify_one();
}

void AVSynchronizer::NotifyVideoFrame(std::shared_ptr<VideoFrameData> videoFrame) {
    if (!videoFrame)
        return;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (videoFrame->flags & AVFrameFlag::kFlush)
            video_frame_queue_.clear();
        video_frame_queue_.push_back(std::move(videoFrame));
    }
    queue_cv_.notify_one();
}

void AVSynchronizer::NotifyAudioFinished() {
    auto audioSamples = std::make_shared<AudioSampleData>();
    audioSamples->flags |= AVFrameFlag::kEOS;
    NotifyAudioSamples(std::move(audioSamples));
}

void AVSynchronizer::NotifyVideoFinished() {
    auto videoFrame = std::make_shared<VideoFrameData>();
    videoFrame->flags |= AVFrameFlag::kEOS;
    NotifyVideoFrame(std::move(videoFrame));
}

void AVSynchronizer::ResetInternalStateLocked() {
    audio_sample_queue_.clear();
    video_frame_queue_.clear();
    audio_stream_info_.Reset();
    video_stream_info_.Reset();
    is_have_audio_ = false;
    has_last_master_clock_ = false;
    last_master_clock_sec_ = 0.0;
    fallback_clock_anchored_ = false;
    fallback_base_pts_sec_ = 0.0;
    consecutive_video_drops_ = 0;
}

void AVSynchronizer::WorkTask() {
    const auto tick_interval = std::chrono::milliseconds(kVideoTickMs);
    auto next_video_tick = std::chrono::steady_clock::now() + tick_interval;

    while (true) {
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            queue_cv_.wait_until(lock, next_video_tick, [this]() {
                return is_abort_.load() || is_reset_.load() || (!is_paused_.load() && !audio_sample_queue_.empty());
            });

            if (is_abort_)
                break;

            if (is_reset_) {
                ResetInternalStateLocked();
                is_reset_ = false;
                next_video_tick = std::chrono::steady_clock::now() + tick_interval;
                continue;
            }
        }

        if (is_paused_) {
            next_video_tick = std::chrono::steady_clock::now() + tick_interval;
            continue;
        }

        // 1. 音频帧直通转发，不受 16ms 节拍延迟影响
        ProcessAudioQueue();

        // 2. 视频按固定 ~16ms 节拍比对 framePts - masterClock
        const auto now = std::chrono::steady_clock::now();
        if (now >= next_video_tick) {
            ProcessVideoQueue();
            next_video_tick += tick_interval;
            if (next_video_tick <= now) {
                next_video_tick = now + tick_interval;
            }
        }
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        audio_sample_queue_.clear();
        video_frame_queue_.clear();
    }
}

void AVSynchronizer::ProcessAudioQueue() {
    while (true) {
        std::shared_ptr<AudioSampleData> audioSamples;
        bool is_eos = false;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (audio_sample_queue_.empty())
                break;

            audioSamples = audio_sample_queue_.front();
            audio_sample_queue_.pop_front();

            if (audioSamples->flags & AVFrameFlag::kFlush) {
                // 仅重置音频侧状态，避免音频 kFlush 误清已先到达的 Seek 后视频帧
                audio_stream_info_.Reset();
                is_have_audio_ = false;
                has_last_master_clock_ = false;
                last_master_clock_sec_ = 0.0;
                fallback_clock_anchored_ = false;
                fallback_base_pts_sec_ = 0.0;
                continue;
            }
            if (audioSamples->flags & AVFrameFlag::kEOS) {
                audio_stream_info_.is_finish = true;
                is_eos = true;
            } else {
                audio_stream_info_.current_time_stamp = audioSamples->GetTimeStampSec();
                if (!is_have_audio_) {
                    is_have_audio_ = true;
                    first_audio_notify_time_ = std::chrono::steady_clock::now();
                }
                fallback_clock_anchored_ = false;
            }
        }

        std::lock_guard<std::mutex> listenerLock(listener_mutex_);
        if (!listener_ptr_)
            continue;
        if (is_eos) {
            listener_ptr_->OnAVSynchronizerNotifyAudioFinished();
        } else {
            listener_ptr_->OnAVSynchronizerNotifyAudioSamples(std::move(audioSamples));
        }
    }
}

std::optional<double> AVSynchronizer::GetMasterClockSec(double candidateVideoPts) {
    // 优先使用 QAudioSink::processedUSecs() 驱动的音频主时钟
    if (is_have_audio_ && !audio_stream_info_.is_finish) {
        MasterClockProvider provider;
        {
            std::lock_guard<std::mutex> lock(clock_provider_mutex_);
            provider = clock_provider_;
        }
        if (provider) {
            if (auto audioClock = provider()) {
                last_master_clock_sec_ = audioClock.value();
                has_last_master_clock_ = true;
                fallback_clock_anchored_ = false;
                return audioClock.value();
            }
            // 首帧音频刚入队，等待设备写入锚定（超过宽限期则降级，避免无声卡环境卡死）
            const auto waited_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                       std::chrono::steady_clock::now() - first_audio_notify_time_)
                                       .count();
            if (waited_ms < kAudioClockGraceMs) {
                return std::nullopt;
            }
        }
    }

    // 无音频流 / 音频已结束 / 音频设备不可用：降级为单调系统时钟
    if (!fallback_clock_anchored_) {
        fallback_base_pts_sec_ = has_last_master_clock_ ? last_master_clock_sec_ : candidateVideoPts;
        fallback_anchor_wall_ = std::chrono::steady_clock::now();
        fallback_clock_anchored_ = true;
    }

    const double elapsed =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - fallback_anchor_wall_).count();
    const double clock_sec = fallback_base_pts_sec_ + elapsed;
    last_master_clock_sec_ = clock_sec;
    has_last_master_clock_ = true;
    return clock_sec;
}

void AVSynchronizer::ProcessVideoQueue() {
    while (true) {
        std::shared_ptr<VideoFrameData> frame_to_render;
        bool is_eos = false;

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (video_frame_queue_.empty())
                break;

            auto videoFrame = video_frame_queue_.front();
            if (videoFrame->flags & AVFrameFlag::kFlush) {
                // 仅重置视频侧状态，避免视频 kFlush 误清已先到达的 Seek 后音频帧
                video_frame_queue_.pop_front();
                video_stream_info_.Reset();
                consecutive_video_drops_ = 0;
                continue;
            }
            if (videoFrame->flags & AVFrameFlag::kEOS) {
                video_stream_info_.is_finish = true;
                video_frame_queue_.pop_front();
                is_eos = true;
            } else {
                const double framePts = videoFrame->GetTimeStampSec();
                const auto masterClockOpt = GetMasterClockSec(framePts);
                if (!masterClockOpt.has_value()) {
                    // 等待音频主时钟完成首帧锚定
                    break;
                }

                const double diff = framePts - masterClockOpt.value();
                if (diff > kEarlyThresholdSec) {
                    // 视频帧早于主时钟超过半个节拍，留在队首等待下一次 16ms 节拍
                    break;
                }

                // 视频帧落后超过阈值：若队列中还有后续非 EOS 帧且未达连续丢帧上限，则真正丢弃
                const bool hasNextVideoFrame = video_frame_queue_.size() > 1 &&
                                               !((*std::next(video_frame_queue_.begin()))->flags & AVFrameFlag::kEOS);
                if (diff < -kLateDropThresholdSec && hasNextVideoFrame &&
                    consecutive_video_drops_ < kMaxConsecutiveDrops) {
                    video_stream_info_.current_time_stamp = framePts;
                    video_frame_queue_.pop_front();
                    ++consecutive_video_drops_;
                    continue;
                }

                // 准点（或兜底显示），出队并准备送显
                video_stream_info_.current_time_stamp = framePts;
                video_frame_queue_.pop_front();
                consecutive_video_drops_ = 0;
                frame_to_render = std::move(videoFrame);
            }
        }

        if (is_eos) {
            std::lock_guard<std::mutex> listenerLock(listener_mutex_);
            if (listener_ptr_)
                listener_ptr_->OnAVSynchronizerNotifyVideoFinished();
            continue;
        }

        if (frame_to_render) {
            std::lock_guard<std::mutex> listenerLock(listener_mutex_);
            if (listener_ptr_)
                listener_ptr_->OnAVSynchronizerNotifyVideoFrame(std::move(frame_to_render));
            // 每个 16ms 节拍最多送显 1 帧，保持稳定帧间隔
            break;
        }
    }
}

}; // namespace AV