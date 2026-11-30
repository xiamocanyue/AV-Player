#pragma once

#include <QtMultimedia/QAudioSink>
#include <QIODevice>
#include <QMutex>
#include <QObject>
#include <QQueue>
#include <QTimer>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>

#include "Interface/AudioSpeaker.h"

namespace AV {

class AudioSpeakerImpl : public QObject, public AudioSpeaker {
    Q_OBJECT

public:
    AudioSpeakerImpl(unsigned int channels, unsigned int sampleRate);
    ~AudioSpeakerImpl() override;

    void Start() override;
    void Pause() override;
    void Resume() override;
    void Flush() override;
    void PlayAudioSamples(std::shared_ptr<AudioSampleData> samples) override;
    void Stop() override;
    std::optional<double> GetClockSec() const override;

private slots:
    void OnTimer();

private:
    struct AudioClockSnapshot {
        int64_t audio_us{0};      ///< 锚定后的音频播放时间（微秒）
        int64_t wall_time_us{0};  ///< 采样时的 steady_clock（微秒）
        bool valid{false};        ///< 是否已锚定首帧音频
        bool running{false};      ///< 设备是否处于活跃播放状态（用于小范围插值）
    };

    void StartInternal();
    void PauseInternal();
    void ResumeInternal();
    void FlushInternal();
    void StopInternal();
    void WritePendingData();
    void UpdateClockSnapshotLocked(bool forceNotRunning = false);
    void ResetClockLocked();
    qint64 CalculateBufferSize() const;
    static int64_t NowSteadyUs();

    unsigned int channels_;
    unsigned int sample_rate_;
    std::unique_ptr<QAudioSink> qaudio_sink_ptr_;
    QIODevice* qaudio_io_device_ptr_;
    QTimer* qtimer_ptr_;
    QMutex mutex_;
    QQueue<std::shared_ptr<AudioSampleData>> audio_queues_;
    bool is_playing_;
    bool is_paused_{false};

    // 主时钟锚点（仅在 GUI 线程持有 mutex_ 时访问）
    bool clock_anchored_{false};
    int64_t base_audio_pts_us_{0};
    int64_t base_processed_us_{0};

    // 供任意线程读取的轻量级时钟快照
    mutable std::mutex clock_mutex_;
    AudioClockSnapshot clock_snapshot_;

    // 缓冲区大小（约 100ms 音频数据）
    static constexpr int kBufferSizeMs = 100;

    // 定时器间隔（10ms）：降低欠载风险并高频刷新 processedUSecs() 快照
    static constexpr int kTimerIntervalMs = 10;

    // 两次采样间允许的最大稳态插值上限（25ms），防止设备欠载/卡顿时时钟失控
    static constexpr int64_t kMaxClockInterpUs = 25000;
};

};
