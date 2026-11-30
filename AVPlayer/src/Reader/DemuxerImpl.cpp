#include "DemuxerImpl.h"

#include "Log.h"

namespace AV {

DeMuxer* DeMuxer::Create() {
    return new DeMuxerImpl();
}    

DeMuxerImpl :: DeMuxerImpl() {
    video_stream_.pipeline_release_callback_ptr =
        std::make_shared<std::function<void()>>([&]() { ReleaseVideoPipelineResource(); });
    audio_stream_.pipeline_release_callback_ptr =
        std::make_shared<std::function<void()>>([&]() { ReleaseAudioPipelineResource(); });

    Start();    
}

DeMuxerImpl::~DeMuxerImpl() {
    Stop();
    std::lock_guard<std::mutex> lock(format_mutex_);
    if (format_ctx_ptr_) avformat_close_input(&format_ctx_ptr_);
}

void DeMuxerImpl::SetListener(DeMuxer::Listener* listener) {
    std::lock_guard<std::mutex> lock(listener_mutex_);
    listener_ptr_ = listener;
}

bool DeMuxerImpl::Open(const std::string& url) {
    std::lock_guard<std::mutex> lock(format_mutex_);
    // 关闭上一个文件，支持连续播放
    if (format_ctx_ptr_) {
        avformat_close_input(&format_ctx_ptr_);
        format_ctx_ptr_ = nullptr;
    }
    audio_stream_.stream_index = -1;
    video_stream_.stream_index = -1;
    audio_stream_.pipeline_resource_count = kPacketResourceCount;
    video_stream_.pipeline_resource_count = kPacketResourceCount;

    if (avformat_open_input(&format_ctx_ptr_, url.c_str(), nullptr, nullptr) != 0) {
        return false;
    }
    if (avformat_find_stream_info(format_ctx_ptr_, nullptr) < 0) {
        avformat_close_input(&format_ctx_ptr_);
        format_ctx_ptr_ = nullptr;
        return false;
    }

    for (unsigned int i = 0; i < format_ctx_ptr_->nb_streams; ++i) {
        if (format_ctx_ptr_->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
            audio_stream_.stream_index = i;
            std::lock_guard<std::mutex> lock(listener_mutex_);
            if (listener_ptr_) listener_ptr_->OnNotifyAudioStream(format_ctx_ptr_->streams[i]);
        } else if (format_ctx_ptr_->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
            video_stream_.stream_index = i;
            std::lock_guard<std::mutex> lock(listener_mutex_);
            if (listener_ptr_) listener_ptr_->OnNotifyVideoStream(format_ctx_ptr_->streams[i]);
        }
    }

    return true;
}

void DeMuxerImpl::Start() {
    if (work_thread_ptr_ && work_thread_ptr_->joinable()) {
        // 线程仍在运行，仅取消暂停
        is_pause_ = false;
        sync_notify_.Notify();
        return;
    }

    is_abort_ = false;
    is_pause_ = false;
    work_thread_ptr_ = std::make_shared<std::thread>(&DeMuxerImpl::WorkTask, this);
    sync_notify_.Notify();
}

void DeMuxerImpl::Pause() { is_pause_ = true; }

void DeMuxerImpl::SeekTo(float progress) {
    seek_progress_ = progress;
    is_seek_ = true;
    sync_notify_.Notify();
}

void DeMuxerImpl::Stop() {
    is_abort_ = true;
    sync_notify_.Notify();
    if (work_thread_ptr_ && work_thread_ptr_->joinable()) work_thread_ptr_->join();
    work_thread_ptr_.reset();
}

float DeMuxerImpl::GetDuration() {
    std::lock_guard<std::mutex> lock(format_mutex_);
    if (!format_ctx_ptr_) return 0;
    return format_ctx_ptr_->duration / static_cast<float>(AV_TIME_BASE);
}

void DeMuxerImpl::WorkTask() {
    while (!is_abort_) {
        if (is_seek_) {
            ProcessSeek();
            continue;
        }

        const bool audio_ready =
            audio_stream_.stream_index >= 0 && audio_stream_.pipeline_resource_count.load() > 0;
        const bool video_ready =
            video_stream_.stream_index >= 0 && video_stream_.pipeline_resource_count.load() > 0;

        if (!is_pause_ && (audio_ready || video_ready)) {
            if (!ReadAndSendPacket()) break;
            continue;
        }

        // 仅在暂停或所有活动流的包配额均已满时才等待唤醒，避免每读 1 包无条件休眠
        sync_notify_.Wait(10);
    }
}

bool DeMuxerImpl::ReadAndSendPacket() {
    std::lock_guard<std::mutex> lock(format_mutex_);
    if (format_ctx_ptr_ == nullptr) {
        is_pause_ = true;
        return true;
    }

    AVPacket packet;
    auto ret = av_read_frame(format_ctx_ptr_, &packet);
    if (ret >= 0) {
        std::lock_guard<std::mutex> lock(listener_mutex_);
        if (listener_ptr_) {
            if (packet.stream_index == audio_stream_.stream_index) {
                --audio_stream_.pipeline_resource_count;
                auto sharedPacket = std::make_shared<AVPacketData>(av_packet_clone(&packet));
                sharedPacket->release_callback_ptr = audio_stream_.pipeline_release_callback_ptr;
                listener_ptr_->OnNotifyAudioPacket(sharedPacket);
            } else if (packet.stream_index == video_stream_.stream_index) {
                --video_stream_.pipeline_resource_count;
                auto sharedPacket = std::make_shared<AVPacketData>(av_packet_clone(&packet));
                sharedPacket->release_callback_ptr = video_stream_.pipeline_release_callback_ptr;
                listener_ptr_->OnNotifyVideoPacket(sharedPacket);
            }
        }
        av_packet_unref(&packet);
    } else if (ret == AVERROR_EOF) {
        is_pause_ = true;
        // 通知监听器 EOF，并向解码器发送 flush 包清空残留状态
        {
            std::lock_guard<std::mutex> listenerLock(listener_mutex_);
            if (listener_ptr_) listener_ptr_->OnDeMuxEOF();

            auto audioFlush = std::make_shared<AVPacketData>(nullptr);
            audioFlush->flags |= AVFrameFlag::kFlush;
            if (listener_ptr_) listener_ptr_->OnNotifyAudioPacket(audioFlush);

            auto videoFlush = std::make_shared<AVPacketData>(nullptr);
            videoFlush->flags |= AVFrameFlag::kFlush;
            if (listener_ptr_) listener_ptr_->OnNotifyVideoPacket(videoFlush);
        }
    } else {
        return false;
    }
    
    return true;
}


void DeMuxerImpl::ProcessSeek() {
    std::lock_guard<std::mutex> lock(format_mutex_);
    if (!format_ctx_ptr_) return;

    const int64_t start_time =
        (format_ctx_ptr_->start_time != AV_NOPTS_VALUE) ? format_ctx_ptr_->start_time : 0;
    const int64_t duration =
        (format_ctx_ptr_->duration != AV_NOPTS_VALUE && format_ctx_ptr_->duration > 0) ? format_ctx_ptr_->duration : 0;
    int64_t timestamp = start_time + static_cast<int64_t>(seek_progress_ * duration);
    if (av_seek_frame(format_ctx_ptr_, -1, timestamp, AVSEEK_FLAG_BACKWARD) < 0) {
        LOGE("DeMuxer", "Seek failed");
    }

    {
        std::lock_guard<std::mutex> listenerLock(listener_mutex_);
        auto audioPacket = std::make_shared<AVPacketData>(nullptr);
        audioPacket->flags |= AVFrameFlag::kFlush;
        listener_ptr_->OnNotifyAudioPacket(audioPacket);

        auto videoPacket = std::make_shared<AVPacketData>(nullptr);
        videoPacket->flags |= AVFrameFlag::kFlush;
        listener_ptr_->OnNotifyVideoPacket(videoPacket);
    }

    seek_progress_ = -1.0f;
    is_seek_ = false;
}


void DeMuxerImpl::ReleaseAudioPipelineResource() {
    ++audio_stream_.pipeline_resource_count;
    sync_notify_.Notify();
}

void DeMuxerImpl::ReleaseVideoPipelineResource() {
    ++video_stream_.pipeline_resource_count;
    sync_notify_.Notify();
}

};