#include "AudioSpeakerImpl.h"

#include <QThread>
#include <QtMultimedia/QAudioDevice>
#include <QtMultimedia/QAudioFormat>
#include <QtMultimedia/QMediaDevices>
#include <algorithm>
#include <chrono>

#include "Log.h"

namespace AV {

AudioSpeaker *AudioSpeaker::Create(unsigned int channels, unsigned int sampleRate) {
    return new AudioSpeakerImpl(channels, sampleRate);
}

AudioSpeakerImpl::AudioSpeakerImpl(unsigned int channels, unsigned int sampleRate)
    : channels_(channels), sample_rate_(sampleRate), qaudio_io_device_ptr_(nullptr), qtimer_ptr_(nullptr),
      is_playing_(false), is_paused_(false) {
    // 构造函数在 GUI 线程调用，直接初始化
    StartInternal();
}

AudioSpeakerImpl::~AudioSpeakerImpl() { StopInternal(); }

int64_t AudioSpeakerImpl::NowSteadyUs() {
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void AudioSpeakerImpl::Start() {
    // QAudioSink/QTimer 必须在 AudioSpeakerImpl 所属线程（GUI 线程）创建和操作
    if (QThread::currentThread() != this->thread()) {
        QMetaObject::invokeMethod(this, &AudioSpeakerImpl::StartInternal, Qt::BlockingQueuedConnection);
    } else {
        StartInternal();
    }
}

void AudioSpeakerImpl::Pause() {
    if (QThread::currentThread() != this->thread()) {
        QMetaObject::invokeMethod(this, &AudioSpeakerImpl::PauseInternal, Qt::BlockingQueuedConnection);
    } else {
        PauseInternal();
    }
}

void AudioSpeakerImpl::Resume() {
    if (QThread::currentThread() != this->thread()) {
        QMetaObject::invokeMethod(this, &AudioSpeakerImpl::ResumeInternal, Qt::BlockingQueuedConnection);
    } else {
        ResumeInternal();
    }
}

void AudioSpeakerImpl::Flush() {
    if (QThread::currentThread() != this->thread()) {
        QMetaObject::invokeMethod(this, &AudioSpeakerImpl::FlushInternal, Qt::BlockingQueuedConnection);
    } else {
        FlushInternal();
    }
}

void AudioSpeakerImpl::Stop() {
    if (QThread::currentThread() != this->thread()) {
        QMetaObject::invokeMethod(this, &AudioSpeakerImpl::StopInternal, Qt::BlockingQueuedConnection);
    } else {
        StopInternal();
    }
}

void AudioSpeakerImpl::StartInternal() {
    QMutexLocker locker(&mutex_);
    if (is_playing_) {
        if (is_paused_ && qaudio_sink_ptr_) {
            qaudio_sink_ptr_->resume();
            is_paused_ = false;
            if (qtimer_ptr_)
                qtimer_ptr_->start(kTimerIntervalMs);
            UpdateClockSnapshotLocked(false);
        }
        return;
    }

    // 设置音频格式
    QAudioFormat format;
    format.setSampleRate(static_cast<int>(sample_rate_));
    format.setChannelCount(static_cast<int>(channels_));
    format.setSampleFormat(QAudioFormat::Int16);

    // 获取默认音频输出设备
    QMediaDevices devices;
    QAudioDevice device = devices.defaultAudioOutput();

    if (!device.isFormatSupported(format)) {
        LOGE("AudioSpeakerImpl", "Audio format not supported, using nearest supported format.");
        format = device.preferredFormat();
    }

    // 计算并设置缓冲区大小（约 100ms 的音频数据）
    qint64 bufferSize = CalculateBufferSize();

    // 创建音频输出设备
    qaudio_sink_ptr_ = std::make_unique<QAudioSink>(device, format);
    qaudio_sink_ptr_->setBufferSize(static_cast<int>(bufferSize));

    qaudio_io_device_ptr_ = qaudio_sink_ptr_->start();

    if (!qaudio_io_device_ptr_) {
        LOGE("AudioSpeakerImpl", "Failed to start audio output device.");
        qaudio_sink_ptr_.reset();
        return;
    }

    is_playing_ = true;
    is_paused_ = false;
    ResetClockLocked();

    // 创建定时器，每 10ms 检查缓冲区写入数据并刷新 processedUSecs() 主时钟快照
    if (!qtimer_ptr_) {
        qtimer_ptr_ = new QTimer(this);
        connect(qtimer_ptr_, &QTimer::timeout, this, &AudioSpeakerImpl::OnTimer);
    }
    qtimer_ptr_->start(kTimerIntervalMs);
}

void AudioSpeakerImpl::PauseInternal() {
    QMutexLocker locker(&mutex_);
    if (!is_playing_ || is_paused_ || !qaudio_sink_ptr_) {
        return;
    }

    // 挂起前先采集当前 processedUSecs() 并冻结时钟
    UpdateClockSnapshotLocked(true);

    if (qtimer_ptr_) {
        qtimer_ptr_->stop();
    }
    qaudio_sink_ptr_->suspend();
    is_paused_ = true;
}

void AudioSpeakerImpl::ResumeInternal() {
    QMutexLocker locker(&mutex_);
    if (!is_playing_) {
        locker.unlock();
        StartInternal();
        return;
    }
    if (!is_paused_ || !qaudio_sink_ptr_) {
        return;
    }

    qaudio_sink_ptr_->resume();
    is_paused_ = false;
    if (qtimer_ptr_) {
        qtimer_ptr_->start(kTimerIntervalMs);
    }
    UpdateClockSnapshotLocked(false);
}

void AudioSpeakerImpl::FlushInternal() {
    QMutexLocker locker(&mutex_);
    audio_queues_.clear();
    ResetClockLocked();

    if (qaudio_sink_ptr_ && is_playing_) {
        qaudio_sink_ptr_->reset();
        qaudio_io_device_ptr_ = qaudio_sink_ptr_->start();
        if (!qaudio_io_device_ptr_) {
            LOGE("AudioSpeakerImpl", "Failed to restart audio output device after flush.");
            is_playing_ = false;
            is_paused_ = false;
            return;
        }
        if (is_paused_) {
            qaudio_sink_ptr_->suspend();
        }
    }
}

void AudioSpeakerImpl::StopInternal() {
    QMutexLocker locker(&mutex_);
    is_playing_ = false;
    is_paused_ = false;

    if (qtimer_ptr_) {
        qtimer_ptr_->stop();
        delete qtimer_ptr_;
        qtimer_ptr_ = nullptr;
    }

    if (qaudio_sink_ptr_) {
        qaudio_sink_ptr_->stop();
        qaudio_sink_ptr_.reset();
    }

    audio_queues_.clear();
    qaudio_io_device_ptr_ = nullptr;
    ResetClockLocked();
}

void AudioSpeakerImpl::ResetClockLocked() {
    clock_anchored_ = false;
    base_audio_pts_us_ = 0;
    base_processed_us_ = 0;

    std::lock_guard<std::mutex> clockLock(clock_mutex_);
    clock_snapshot_ = AudioClockSnapshot{};
}

void AudioSpeakerImpl::UpdateClockSnapshotLocked(bool forceNotRunning) {
    if (!clock_anchored_ || !qaudio_sink_ptr_) {
        return;
    }

    const int64_t processed = qaudio_sink_ptr_->processedUSecs();
    const int64_t delta_processed = std::max<int64_t>(0, processed - base_processed_us_);
    const int64_t audio_us = base_audio_pts_us_ + delta_processed;
    const bool active =
        !forceNotRunning && is_playing_ && !is_paused_ && qaudio_sink_ptr_->state() == QAudio::ActiveState;

    std::lock_guard<std::mutex> clockLock(clock_mutex_);
    clock_snapshot_.audio_us = audio_us;
    clock_snapshot_.wall_time_us = NowSteadyUs();
    clock_snapshot_.valid = true;
    clock_snapshot_.running = active;
}

std::optional<double> AudioSpeakerImpl::GetClockSec() const {
    AudioClockSnapshot snap;
    {
        std::lock_guard<std::mutex> clockLock(clock_mutex_);
        snap = clock_snapshot_;
    }
    if (!snap.valid) {
        return std::nullopt;
    }

    int64_t audio_us = snap.audio_us;
    if (snap.running) {
        int64_t delta_us = NowSteadyUs() - snap.wall_time_us;           // 1006 - 1000 = 6 ms
        delta_us = std::clamp<int64_t>(delta_us, 0, kMaxClockInterpUs); // 没超过 25ms 上限，仍为 6 ms
        audio_us += delta_us;                                           // 10000 + 6 = 10006 ms (10.006 秒)
    }
    return static_cast<double>(audio_us) * 1e-6;
}

qint64 AudioSpeakerImpl::CalculateBufferSize() const {
    // 计算 100ms 音频数据所需的字节数
    // 采样率 * 通道数 * 每样本字节数 * 时间(秒)
    qint64 bytes_per_second = static_cast<qint64>(sample_rate_) * channels_ * sizeof(int16_t);
    qint64 buffer_size = bytes_per_second * kBufferSizeMs / 1000;
    return buffer_size;
}

void AudioSpeakerImpl::PlayAudioSamples(std::shared_ptr<AudioSampleData> samples) {
    if (!samples) {
        return;
    }

    QMutexLocker locker(&mutex_);
    if (!is_playing_) {
        return;
    }

    // 仅入队；写入设备由 OnTimer（GUI 线程）统一处理，
    // 避免从音频线程调用 QAudioSink/QIODevice 触发 Qt 内部定时器的跨线程错误。
    audio_queues_.enqueue(std::move(samples));
}

void AudioSpeakerImpl::WritePendingData() {
    if (!qaudio_io_device_ptr_ || !is_playing_ || is_paused_ || !qaudio_sink_ptr_) {
        return;
    }

    // 从队列中取出数据并写入，直到缓冲区满或队列为空
    while (!audio_queues_.isEmpty()) {
        // 实时检查缓冲区可用空间
        qint64 bytes_free = qaudio_sink_ptr_->bytesFree();
        if (bytes_free <= 0) {
            // 缓冲区已满，等待下次调用
            break;
        }

        auto samples = audio_queues_.head();
        if (!samples) {
            audio_queues_.dequeue();
            continue;
        }

        const int16_t *data = samples->pcm_data.data() + samples->offset;
        size_t remaining_samples = samples->pcm_data.size() - samples->offset;
        size_t data_size = remaining_samples * sizeof(int16_t);

        if (data_size == 0) {
            // 这个样本已经处理完，移除它
            audio_queues_.dequeue();
            continue;
        }

        // 计算可以写入的字节数（不超过可用空间）
        qint64 can_write_bytes = std::min(static_cast<qint64>(data_size), bytes_free);

        // 写入数据
        qint64 write_bytes = qaudio_io_device_ptr_->write(reinterpret_cast<const char *>(data), can_write_bytes);

        if (write_bytes < 0) {
            LOGE("AudioSpeakerImpl", "Failed to write audio data to device.");
            audio_queues_.dequeue();
            break;
        }
        if (write_bytes == 0) {
            // 无法写入更多数据，退出循环
            break;
        }

        // 首帧有效音频真正写入设备时，记录 processedUSecs() 基准锚点
        if (!clock_anchored_) {
            base_audio_pts_us_ = static_cast<int64_t>(samples->GetTimeStampSec() * 1e6);
            base_processed_us_ = qaudio_sink_ptr_->processedUSecs();
            clock_anchored_ = true;
        }

        // 更新已写入的字节数
        size_t write_sample = write_bytes / sizeof(int16_t);
        samples->offset += write_sample;

        // 如果这个样本的所有数据都已写入，从队列中移除
        if (samples->offset >= samples->pcm_data.size()) {
            audio_queues_.dequeue();
        }
    }

    // 每次定时器触发均刷新 processedUSecs() 时钟快照
    UpdateClockSnapshotLocked(false);
}

void AudioSpeakerImpl::OnTimer() {
    // 定时器触发时，检查缓冲区并写入待处理的数据
    QMutexLocker locker(&mutex_);
    WritePendingData();
}

}; // namespace AV
