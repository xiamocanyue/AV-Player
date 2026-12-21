#include "PlayerImpl.h"

#include <algorithm>
#include <optional>

#include "Core/SyncNotify.h"
#include "Define/FileWriterParameter.h"
#include "Log.h"
#include "Writer/FileWriter.h"

static const char* kPlayerImplTag = "PlayerImpl";

namespace AV {

Player* Player::Create(std::shared_ptr<GLContext> glContext) { return new PlayerImpl(glContext); }

PlayerImpl::PlayerImpl(std::shared_ptr<GLContext> glContext) : gl_ctx_(glContext), taskpool_gl_ctx_(glContext) {
    task_pool_ = std::make_shared<TaskPool>();
    InitTaskPoolGLContext();

    // 文件读取器
    file_reader_ = std::make_shared<FileReader>();

    // 音视频同步器
    av_synchronizer_ = std::make_shared<AVSynchronizer>(gl_ctx_);

    // 音视频处理管线
    audio_pipeline_ = std::shared_ptr<AudioPipeline>(AudioPipeline::Create(2, 44100));
    video_pipeline_ = std::shared_ptr<VideoPipeline>(VideoPipeline::Create(gl_ctx_));

    // 音频输出设备
    audio_speaker_ = std::shared_ptr<AudioSpeaker>(AudioSpeaker::Create(2, 44100));

    // 为纹理池提供退出兜底的共享 GL 上下文任务池
    video_pipeline_->SetTaskPool(task_pool_);

    // 将 QAudioSink::processedUSecs() 主时钟注入音画同步器
    av_synchronizer_->SetMasterClockProvider([this]() -> std::optional<double> {
        return audio_speaker_ ? audio_speaker_->GetClockSec() : std::nullopt;
    });

    // 串联各个模块
    file_reader_->SetListener(this);
    av_synchronizer_->SetListener(this);
    audio_pipeline_->SetListener(this);
    video_pipeline_->SetListener(this);
}

PlayerImpl::~PlayerImpl() {
    file_reader_->Stop();
    av_synchronizer_->Stop();
    video_pipeline_->Stop();
    if (audio_speaker_) audio_speaker_->Stop();
    {
        std::lock_guard<std::mutex> lock(display_mutex_);
        for (auto display : displays_set_) {
            display->Clear();
        }
        displays_set_.clear();
    }

    file_reader_ = nullptr;
    av_synchronizer_ = nullptr;
    audio_pipeline_ = nullptr;
    video_pipeline_ = nullptr;
    audio_speaker_ = nullptr;
    file_writer_ = nullptr;

    DestroyTaskPoolGLContext();
}

void PlayerImpl::InitTaskPoolGLContext() {
    task_pool_->SubmitTask([this]() {
        taskpool_gl_ctx_->Initialize();
        taskpool_gl_ctx_->MakeCurrent();
    });
}

void PlayerImpl::DestroyTaskPoolGLContext() {
    SyncNotify notifier;
    task_pool_->SubmitTask([&]() {
        taskpool_gl_ctx_->MakeCurrent();
        taskpool_gl_ctx_->Destroy();
        notifier.Notify();
    });
    notifier.Wait();
}

void PlayerImpl::AttachDisplayView(std::shared_ptr<VideoDisplay> displayView) {
    std::lock_guard<std::mutex> lock(display_mutex_);
    displayView->SetTaskPool(task_pool_);
    displays_set_.insert(displayView);
}

void PlayerImpl::DetachDisplayView(std::shared_ptr<VideoDisplay> displayView) {
    std::lock_guard<std::mutex> lock(display_mutex_);
    displayView->Clear();
    displays_set_.erase(displayView);
}

void PlayerImpl::SetPlaybackListener(std::shared_ptr<PlaybackListener> listener) {
    std::lock_guard<std::mutex> lock(playback_listener_mutex_);
    playback_listener_ptr_ = listener;
}

bool PlayerImpl::Open(std::string& filePath, std::shared_ptr<HlsRequest> hls) {
    if (!file_reader_) return false;
    file_reader_->SetUseGpu(is_use_gpu_);
    is_eof_notify_ = false;
    hls_video_ = static_cast<bool>(hls);
    return file_reader_->Open(filePath, std::move(hls));
}

void PlayerImpl::Play() {
    if (video_pipeline_) video_pipeline_->Start();  // 重启渲染线程（支持连续播放）
    if (audio_speaker_) audio_speaker_->Start();    // 启动或恢复音频输出设备（支持暂停恢复与连续播放）
    if (av_synchronizer_) av_synchronizer_->Resume();
    if (file_reader_) file_reader_->Start();
    is_playing_ = true;

    std::lock_guard<std::mutex> lock(playback_listener_mutex_);
    if (playback_listener_ptr_) playback_listener_ptr_->NotifyPlaybackStarted();
}

void PlayerImpl::Pause() {
    if (!file_reader_) return;
    file_reader_->Pause();
    if (av_synchronizer_) av_synchronizer_->Pause();
    if (audio_speaker_) audio_speaker_->Pause();
    is_playing_ = false;

    std::lock_guard<std::mutex> lock(playback_listener_mutex_);
    if (playback_listener_ptr_) playback_listener_ptr_->NotifyPlaybackPaused();
}

void PlayerImpl::Stop() {
    if (file_reader_) file_reader_->Stop();
    if (av_synchronizer_) av_synchronizer_->Reset();
    if (video_pipeline_) video_pipeline_->Stop();
    if (audio_speaker_) audio_speaker_->Stop();
    is_playing_ = false;
}

void PlayerImpl::SeekTo(float progress) {
    if (!file_reader_) return;
    progress = std::clamp(progress, 0.0f, 1.0f);

    const bool was_playing = IsPlaying();
    if (was_playing) {
        file_reader_->Pause();
        if (av_synchronizer_) av_synchronizer_->Pause();
        if (audio_speaker_) audio_speaker_->Pause();
    }

    is_eof_notify_ = false;
    if (audio_speaker_) audio_speaker_->Flush();
    if (av_synchronizer_) av_synchronizer_->Reset();
    file_reader_->SeekTo(progress);

    if (was_playing) {
        if (audio_speaker_) audio_speaker_->Resume();
        if (av_synchronizer_) av_synchronizer_->Resume();
        file_reader_->Start();
    }
}

bool PlayerImpl::IsPlaying() { return is_playing_; }

std::shared_ptr<VideoFilter> PlayerImpl::AddVideoFilter(VideoFilterType type) {
    return video_pipeline_ ? video_pipeline_->AddVideoFilter(type) : nullptr;
}

void PlayerImpl::RemoveVideoFilter(VideoFilterType type) {
    if (video_pipeline_) video_pipeline_->RemoveVideoFilter(type);
}

bool PlayerImpl::StartRecording(const std::string& outputFilePath, int flags) {
    std::lock_guard<std::mutex> lock(file_writer_mutex_);
    if (file_writer_) file_writer_->StopWriter();
    file_writer_ = std::make_shared<FileWriter>(gl_ctx_);
    file_writer_->SetUseGpu(is_use_gpu_);

    FileWriterParameter parameters;
    parameters.width = file_reader_->GetVideoWidth();
    parameters.height = file_reader_->GetVideoHeight();
    is_recording_ = file_writer_->StartWriter(outputFilePath, parameters, flags);
    return is_recording_;
}

void PlayerImpl::StopRecording() {
    std::lock_guard<std::mutex> lock(file_writer_mutex_);
    if (file_writer_) {
        file_writer_->StopWriter();
        file_writer_ = nullptr;
    }
    is_recording_ = false;
}

bool PlayerImpl::IsRecording() { return is_recording_; }

void PlayerImpl::SetUseGpu(bool useGpu) { is_use_gpu_ = useGpu; }

bool PlayerImpl::IsUsingGpu() { return is_use_gpu_; }

// 继承自FileReader::Listener
void PlayerImpl::OnFileReaderNotifyAudioSamples(std::shared_ptr<AudioSampleData> audioSamples) {
    if (av_synchronizer_) av_synchronizer_->NotifyAudioSamples(audioSamples);
}

void PlayerImpl::OnFileReaderNotifyVideoFrame(std::shared_ptr<VideoFrameData> videoFrame) {
    if (av_synchronizer_) av_synchronizer_->NotifyVideoFrame(videoFrame);
}

void PlayerImpl::OnFileReaderNotifyAudioFinished() {
    if (av_synchronizer_) av_synchronizer_->NotifyAudioFinished();
}

void PlayerImpl::OnFileReaderNotifyVideoFinished() {
    if (av_synchronizer_) av_synchronizer_->NotifyVideoFinished();
}

// 继承自AVSynchronizer::Listener
void PlayerImpl::OnAVSynchronizerNotifyAudioSamples(std::shared_ptr<AudioSampleData> audioSamples) {
    if (audio_pipeline_) audio_pipeline_->NotifyAudioSamples(audioSamples);
}

void PlayerImpl::OnAVSynchronizerNotifyVideoFrame(std::shared_ptr<VideoFrameData> videoFrame) {
    if (video_pipeline_) video_pipeline_->NotifyVideoFrame(videoFrame);
}

void PlayerImpl::OnAVSynchronizerNotifyAudioFinished() {
    if (audio_pipeline_) audio_pipeline_->NotifyAudioFinished();
}

void PlayerImpl::OnAVSynchronizerNotifyVideoFinished() {
    if (video_pipeline_) video_pipeline_->NotifyVideoFinished();
}

// 继承自AudioPipeline::Listener
void PlayerImpl::OnAudioPipelineNotifyAudioSamples(std::shared_ptr<AudioSampleData> audioSamples) {
    if (audio_speaker_) audio_speaker_->PlayAudioSamples(audioSamples);

    {
        std::lock_guard<std::mutex> lock(file_writer_mutex_);
        if (file_writer_) file_writer_->NotifyAudioSamples(audioSamples);
    }

    if (hls_video_) return; // HLS 进度按实际送显的视频帧更新，兼容无音轨视频。
    std::lock_guard<std::mutex> lock(playback_listener_mutex_);
    if (playback_listener_ptr_) {
        double currentTime = audioSamples->GetTimeStampSec();
        if (audio_speaker_) {
            if (auto masterClock = audio_speaker_->GetClockSec()) {
                currentTime = *masterClock;
            }
        }
        playback_listener_ptr_->NotifyPlaybackTimeChanged(static_cast<float>(currentTime), file_reader_->GetDuration());
    }
}

void PlayerImpl::OnAudioPipelineNotifyFinished() {
    if (!hls_video_) NotifyEofOnce();

    std::lock_guard<std::mutex> lock(file_writer_mutex_);
    if (file_writer_) file_writer_->NotifyAudioFinished();
}

// 继承自VideoPipeline::Listener
void PlayerImpl::OnVideoPipelineNotifyVideoFrame(std::shared_ptr<VideoFrameData> videoFrame) {
    if (!videoFrame) {
        LOGE(kPlayerImplTag, "OnVideoPipelineNotifyVideoFrame: received null frame");
        return;
    }

    {
        std::lock_guard<std::mutex> lock(display_mutex_);
        for (const auto& display : displays_set_) {
            display->Render(videoFrame, VideoDisplay::EContentMode::kScaleAspectFit);
        }
    }
    if (hls_video_) {
        std::lock_guard<std::mutex> lock(playback_listener_mutex_);
        if (playback_listener_ptr_)
            playback_listener_ptr_->NotifyPlaybackTimeChanged(videoFrame->GetTimeStamp(), file_reader_->GetDuration());
    }
    std::lock_guard<std::mutex> lock(file_writer_mutex_);
    if (file_writer_) file_writer_->NotifyVideoFrame(videoFrame);
}

void PlayerImpl::OnVideoPipelineNotifyFinished() {
    NotifyEofOnce();

    std::lock_guard<std::mutex> lock(file_writer_mutex_);
    if (file_writer_) file_writer_->NotifyVideoFinished();
}

void PlayerImpl::NotifyEofOnce() {
    bool expected = false;
    if (!is_eof_notify_.compare_exchange_strong(expected, true)) return;
    std::lock_guard<std::mutex> lock(playback_listener_mutex_);
    if (playback_listener_ptr_) playback_listener_ptr_->NotifyPlaybackEOF();
}

}  // namespace AV
