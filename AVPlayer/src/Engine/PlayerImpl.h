#pragma once 
#include <unordered_set>

#include "AVSynchronizer.h"
#include "Core/TaskPool.h"
#include "Player.h"
#include "Interface/AudioPipeline.h"
#include "Interface/AudioSpeaker.h"
#include "Reader/FileReader.h"
#include "Interface/VideoDisplay.h"
#include "Interface/VideoPipeline.h"

namespace AV {

class FileWriter;

class PlayerImpl : public Player,
               public FileReader::Listener,
               public AVSynchronizer::Listener,
               public AudioPipeline::Listener,
               public VideoPipeline::Listener {
public:
    PlayerImpl(std::shared_ptr<GLContext> glContext);
    ~PlayerImpl() override;

    void AttachDisplayView(std::shared_ptr<VideoDisplay> displayView) override;
    void DetachDisplayView(std::shared_ptr<VideoDisplay> displayView) override;

    void SetPlaybackListener(std::shared_ptr<PlaybackListener> listener) override;

    bool Open(std::string& filePath, std::shared_ptr<HlsRequest> hls = {}) override;
    void Play() override;
    void Pause() override;
    void Stop() override;
    void SeekTo(float progress) override;
    bool IsPlaying() override;

    std::shared_ptr<VideoFilter> AddVideoFilter(VideoFilterType type) override;
    void RemoveVideoFilter(VideoFilterType type) override;

    bool StartRecording(const std::string& outputFilePath, int flags) override;
    void StopRecording() override;
    bool IsRecording() override;

    void SetUseGpu(bool useGpu) override;
    bool IsUsingGpu() override;

private:
    void InitTaskPoolGLContext();
    void DestroyTaskPoolGLContext();
    void NotifyEofOnce();

    // 继承自FileReader::Listener
    void OnFileReaderNotifyAudioSamples(std::shared_ptr<AudioSampleData>) override;
    void OnFileReaderNotifyVideoFrame(std::shared_ptr<VideoFrameData>) override;
    void OnFileReaderNotifyAudioFinished() override;
    void OnFileReaderNotifyVideoFinished() override;

    // 继承自AVSynchronizer::Listener
    void OnAVSynchronizerNotifyAudioSamples(std::shared_ptr<AudioSampleData>) override;
    void OnAVSynchronizerNotifyVideoFrame(std::shared_ptr<VideoFrameData>) override;
    void OnAVSynchronizerNotifyAudioFinished() override;
    void OnAVSynchronizerNotifyVideoFinished() override;

    // 继承自IAudioPipeline::Listener
    void OnAudioPipelineNotifyAudioSamples(std::shared_ptr<AudioSampleData>) override;
    void OnAudioPipelineNotifyFinished() override;

    // 继承自IVideoPipeline::Listener
    void OnVideoPipelineNotifyVideoFrame(std::shared_ptr<VideoFrameData>) override;
    void OnVideoPipelineNotifyFinished() override;

private:
    std::shared_ptr<GLContext> gl_ctx_;
    std::shared_ptr<GLContext> taskpool_gl_ctx_;

    std::shared_ptr<PlaybackListener> playback_listener_ptr_;
    std::mutex playback_listener_mutex_;

    // 文件读取器
    std::shared_ptr<FileReader> file_reader_;

    // 音画同步
    std::shared_ptr<AVSynchronizer> av_synchronizer_;

    // 音视频处理管线
    std::shared_ptr<AudioPipeline> audio_pipeline_;
    std::shared_ptr<VideoPipeline> video_pipeline_;

    // 音频扬声器
    std::shared_ptr<AudioSpeaker> audio_speaker_;

    // 视频播放
    std::unordered_set<std::shared_ptr<VideoDisplay>> displays_set_;
    std::mutex display_mutex_;

    // 视频录制
    std::shared_ptr<FileWriter> file_writer_;
    std::mutex file_writer_mutex_;

    // 用于执行需要GL环境的操作，例如销毁纹理等
    std::shared_ptr<TaskPool> task_pool_;

    std::atomic<bool> hls_video_{false};
    std::atomic<bool> is_playing_{false};
    std::atomic<bool> is_recording_{false};
    std::atomic<bool> is_use_gpu_{false};  // 是否使用 GPU 编解码（默认 false）
    std::atomic<bool> is_eof_notify_{false};  ///< 防止音频/视频两路重复上报 EOF
};

} ;