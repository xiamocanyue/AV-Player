#include "DemuxerImpl.h"

#include "Log.h"
#include <algorithm>

namespace AV {

DeMuxer* DeMuxer::Create() {
    return new DeMuxerImpl();
}    

DeMuxerImpl :: DeMuxerImpl() {
    video_stream_.pipeline_release_callback_ptr =
        std::make_shared<std::function<void()>>([&]() { ReleaseVideoPipelineResource(); });
    audio_stream_.pipeline_release_callback_ptr =
        std::make_shared<std::function<void()>>([&]() { ReleaseAudioPipelineResource(); });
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

int DeMuxerImpl::Interrupt(void* opaque) {
    const auto& self = *static_cast<DeMuxerImpl*>(opaque);
    return self.is_abort_ || self.hls_->cancelled || self.io_error_ < 0 ||
           std::chrono::steady_clock::now() >= self.deadline_;
}

namespace {
constexpr int kOpenSeconds = 30;
constexpr int kProbeSeconds = 30;
constexpr int kReadSeconds = 10;
constexpr int kMaxRetries = 3;

bool IsTransient(int error) {
    return error == AVERROR(EIO) || error == AVERROR(ETIMEDOUT) || error == AVERROR(EAGAIN) ||
           error == AVERROR(ECONNRESET) || error == AVERROR(ECONNREFUSED) || error == AVERROR(ECONNABORTED) ||
           error == AVERROR(ENETUNREACH) || error == AVERROR(EPIPE) || error == AVERROR_HTTP_SERVER_ERROR;
}
} // namespace

void DeMuxerImpl::ResetDeadline(int seconds) {
    deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    io_error_ = 0;
}

bool DeMuxerImpl::Retry(const char* stage, int error) {
    if (is_abort_ || hls_->cancelled) return false;
    char buffer[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(error, buffer, sizeof(buffer));
    const char* message = error == AVERROR(ETIMEDOUT) ? "timeout" : buffer;
    if (!IsTransient(error) || hls_->retries >= kMaxRetries) {
        if (error == AVERROR_HTTP_NOT_FOUND) hls_->failure = HlsRequest::Failure::NotFound;
        else if (error == AVERROR(ETIMEDOUT)) hls_->failure = HlsRequest::Failure::Timeout;
        else if (IsTransient(error)) hls_->failure = HlsRequest::Failure::Network;
        LOGE("HLS", "%s failed: %s (%d), retries=%d", stage, message, error, hls_->retries);
        return false;
    }
    const int delay = 1 << hls_->retries;
    ++hls_->retries;
    LOGW("HLS", "%s: %s (%d), retry %d/%d in %ds", stage, message, error, hls_->retries, kMaxRetries, delay);
    if (hls_->onRetry) hls_->onRetry(hls_->retries, delay);
    // Stop 和切换条目不能被退避等待阻塞。
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(delay);
    while (!is_abort_ && !hls_->cancelled) {
        if (std::chrono::steady_clock::now() >= until) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return false;
}

// 在 FFmpeg 跳过失败的分片之前重试同一请求。沿用原始 io_open 的协议限制和中断回调。
int DeMuxerImpl::OpenUrl(AVFormatContext* ctx, AVIOContext** pb, const char* url, int flags,
                         AVDictionary** options) {
    auto& self = *static_cast<DeMuxerImpl*>(ctx->opaque);
    for (;;) {
        if (Interrupt(&self)) return AVERROR_EXIT;
        AVDictionary* copy = nullptr;
        int result = av_dict_copy(&copy, options ? *options : nullptr, 0);
        if (result >= 0) result = av_dict_set_int(&copy, "rw_timeout", kReadSeconds * AV_TIME_BASE, 0);
        if (result >= 0) result = self.io_open_(ctx, pb, url, flags, &copy);
        if (result >= 0 && options) {
            av_dict_free(options);
            *options = copy;
            return result;
        }
        av_dict_free(&copy);
        if (result >= 0) return result;
        // 建连时提前关闭与读到点播结尾是两种情况。
        if (result == AVERROR_EOF) result = AVERROR(EIO);
        if (Interrupt(&self)) return result;
        // 剩余时间不足以退避时，交给外层重开，避免同一次失败扣两次重试次数。
        const int attempts = self.hls_->retries;
        if (!IsTransient(result) || attempts >= kMaxRetries ||
            std::chrono::steady_clock::now() + std::chrono::seconds(1 << attempts) >= self.deadline_ ||
            !self.Retry("HTTP", result)) {
            self.io_error_ = result;
            return result;
        }
    }
}

bool DeMuxerImpl::OpenHls(const std::string& url) {
    AVInputFormat* input = av_find_input_format("hls");
    if (!input) return false;
    while (!hls_->cancelled && !is_abort_) {
        format_ctx_ptr_ = avformat_alloc_context();
        if (!format_ctx_ptr_) return false;
        format_ctx_ptr_->interrupt_callback = {Interrupt, this};
        format_ctx_ptr_->opaque = this;
        io_open_ = format_ctx_ptr_->io_open;
        format_ctx_ptr_->io_open = OpenUrl;
        AVDictionary* options = nullptr;
        // 禁止网络清单引用本地文件。
        av_dict_set(&options, "protocol_whitelist", "http,https,tcp,tls,crypto,httpproxy", 0);
        // 固定选一路播放，无需提前为每个清晰度再建立一条分片连接。
        av_dict_set(&options, "http_multiple", "0", 0);
        const char* stage = "open";
        ResetDeadline(kOpenSeconds);
        int result = avformat_open_input(&format_ctx_ptr_, url.c_str(), input, &options);
        av_dict_free(&options);
        if (result >= 0 && !Interrupt(this)) {
            stage = "probe";
            ResetDeadline(kProbeSeconds);
            result = avformat_find_stream_info(format_ctx_ptr_, nullptr);
        }
        if (result >= 0 && !Interrupt(this)) {
            if (format_ctx_ptr_->duration > 0) return true;
            result = AVERROR_INVALIDDATA;
        }
        // 中断后 FFmpeg 可能仍返回部分探测结果。重建上下文，避免沿用已失效的连接。
        if (io_error_ < 0) result = io_error_;
        else if (std::chrono::steady_clock::now() >= deadline_) result = AVERROR(ETIMEDOUT);
        avformat_close_input(&format_ctx_ptr_);
        if (!Retry(stage, result)) return false;
    }
    return false;
}

bool DeMuxerImpl::Open(const std::string& url, std::shared_ptr<HlsRequest> hls) {
    Stop();
    std::lock_guard<std::mutex> lock(format_mutex_);
    // 关闭上一个文件，支持连续播放
    if (format_ctx_ptr_) {
        avformat_close_input(&format_ctx_ptr_);
        format_ctx_ptr_ = nullptr;
    }
    hls_ = std::move(hls);
    is_abort_ = false;
    seek_progress_ = -1.0f;
    duration_ = 0;
    first_dts_us_ = seek_target_us_ = AV_NOPTS_VALUE;
    audio_stream_.stream_index = -1;
    video_stream_.stream_index = -1;
    audio_stream_.pipeline_resource_count = kPacketResourceCount;
    video_stream_.pipeline_resource_count = kPacketResourceCount;

    if (!hls_) {
        if (avformat_open_input(&format_ctx_ptr_, url.c_str(), nullptr, nullptr) < 0) return false;
        if (avformat_find_stream_info(format_ctx_ptr_, nullptr) < 0) {
            avformat_close_input(&format_ctx_ptr_);
            return false;
        }
    } else {
        if (!OpenHls(url)) return false;
        // 主清单固定选择一路视频和关联音轨，避免混用不同清晰度。
        const int video = av_find_best_stream(format_ctx_ptr_, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        if (video < 0 || !avcodec_find_decoder(format_ctx_ptr_->streams[video]->codecpar->codec_id)) {
            avformat_close_input(&format_ctx_ptr_);
            return false;
        }
        const int audio = av_find_best_stream(format_ctx_ptr_, AVMEDIA_TYPE_AUDIO, -1, video, nullptr, 0);
        for (unsigned i = 0; i < format_ctx_ptr_->nb_streams; ++i) {
            if (static_cast<int>(i) != video && static_cast<int>(i) != audio)
                format_ctx_ptr_->streams[i]->discard = AVDISCARD_ALL;
        }
    }
    if (format_ctx_ptr_->duration > 0)
        duration_ = format_ctx_ptr_->duration / static_cast<float>(AV_TIME_BASE);
    for (unsigned int i = 0; i < format_ctx_ptr_->nb_streams; ++i) {
        if (format_ctx_ptr_->streams[i]->discard == AVDISCARD_ALL) continue;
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
    sync_notify_.Notify();
}

void DeMuxerImpl::Stop() {
    is_abort_ = true;
    sync_notify_.Notify();
    if (work_thread_ptr_ && work_thread_ptr_->joinable()) work_thread_ptr_->join();
    work_thread_ptr_.reset();
    if (hls_) {
        avformat_close_input(&format_ctx_ptr_);
        hls_.reset();
    }
}

float DeMuxerImpl::GetDuration() {
    return duration_.load();
}

void DeMuxerImpl::WorkTask() {
    while (!is_abort_) {
        const float progress = seek_progress_.exchange(-1.0f);
        if (progress >= 0) {
            ProcessSeek(progress);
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

    AVPacket packet{};
    if (hls_) ResetDeadline(kReadSeconds);
    auto ret = av_read_frame(format_ctx_ptr_, &packet);
    if (hls_ && (is_abort_ || hls_->cancelled)) {
        av_packet_unref(&packet);
        return false;
    }
    if (hls_ && (Interrupt(this) || (ret < 0 && ret != AVERROR_EOF))) {
        av_packet_unref(&packet);
        int error = io_error_ < 0 ? io_error_ : ret;
        if (!io_error_ && std::chrono::steady_clock::now() >= deadline_) error = AVERROR(ETIMEDOUT);
        const bool reconnect = Retry("read", error);
        if (!is_abort_ && !hls_->cancelled && hls_->onReadError) hls_->onReadError(reconnect);
        return false;
    }
    if (hls_ && ret >= 0 && first_dts_us_ == AV_NOPTS_VALUE && packet.dts != AV_NOPTS_VALUE) {
        first_dts_us_ = av_rescale_q(packet.dts, format_ctx_ptr_->streams[packet.stream_index]->time_base,
                                     AVRational{1, AV_TIME_BASE});
    }
    if (hls_ && seek_target_us_ != AV_NOPTS_VALUE &&
        (ret == AVERROR_EOF || (ret >= 0 && packet.stream_index == video_stream_.stream_index))) {
        const auto time_base = format_ctx_ptr_->streams[video_stream_.stream_index]->time_base;
        const bool too_late = ret == AVERROR_EOF || (packet.pts != AV_NOPTS_VALUE &&
            av_rescale_q(packet.pts, time_base, AVRational{1, AV_TIME_BASE}) > seek_target_us_);
        if (too_late && seek_target_us_ - preroll_us_ > first_dts_us_) {
            av_packet_unref(&packet);
            preroll_us_ *= 2;
            if (SeekHls()) return true;
            if (!is_abort_ && !hls_->cancelled && hls_->onReadError) hls_->onReadError(false);
            return false;
        }
        seek_target_us_ = AV_NOPTS_VALUE;
    }
    if (hls_ && ret >= 0 && format_ctx_ptr_->start_time != AV_NOPTS_VALUE) {
        // TS 起点不一定为零，两轨减去相同的起点以保留相对偏移。
        const auto base = av_rescale_q(format_ctx_ptr_->start_time, AVRational{1, AV_TIME_BASE},
                                      format_ctx_ptr_->streams[packet.stream_index]->time_base);
        if (packet.pts != AV_NOPTS_VALUE) packet.pts -= base;
        if (packet.dts != AV_NOPTS_VALUE) packet.dts -= base;
    }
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
        if (hls_) {
            // 末尾仍有预读数据，按顺序排空，不能像 Seek 一样清队列。
            std::lock_guard<std::mutex> listenerLock(listener_mutex_);
            if (!listener_ptr_) return false;
            if (audio_stream_.stream_index >= 0) {
                auto end = std::make_shared<AVPacketData>(nullptr);
                end->flags = AVFrameFlag::kEOS;
                listener_ptr_->OnNotifyAudioPacket(end);
            }
            auto end = std::make_shared<AVPacketData>(nullptr);
            end->flags = AVFrameFlag::kEOS;
            listener_ptr_->OnNotifyVideoPacket(end);
            return true;
        }
        // 本地文件沿用原有结束通知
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


bool DeMuxerImpl::SeekHls() {
    // FFmpeg 4.4 的 HLS 可能跳到目标之后的关键帧。提前定位，再解码到目标位置。
    ResetDeadline(kReadSeconds);
    const auto timestamp = std::max(first_dts_us_, seek_target_us_ - preroll_us_);
    return av_seek_frame(format_ctx_ptr_, -1, timestamp, AVSEEK_FLAG_BACKWARD) >= 0 && !Interrupt(this);
}

void DeMuxerImpl::ProcessSeek(float progress) {
    std::lock_guard<std::mutex> lock(format_mutex_);
    if (!format_ctx_ptr_) return;

    const int64_t start_time =
        (format_ctx_ptr_->start_time != AV_NOPTS_VALUE) ? format_ctx_ptr_->start_time : 0;
    const int64_t duration =
        (format_ctx_ptr_->duration != AV_NOPTS_VALUE && format_ctx_ptr_->duration > 0) ? format_ctx_ptr_->duration : 0;
    int64_t position = static_cast<int64_t>(progress * duration);
    if (hls_) {
        const auto fps = format_ctx_ptr_->streams[video_stream_.stream_index]->avg_frame_rate;
        const int64_t frame_us = fps.num > 0 && fps.den > 0 ? av_rescale(AV_TIME_BASE, fps.den, fps.num) : 100000;
        position = std::min(position, std::max<int64_t>(0, duration - frame_us));
        if (first_dts_us_ == AV_NOPTS_VALUE) first_dts_us_ = start_time;
        seek_target_us_ = start_time + position;
        preroll_us_ = AV_TIME_BASE;
    }
    const bool ok = hls_ ? SeekHls()
                         : av_seek_frame(format_ctx_ptr_, -1, start_time + position, AVSEEK_FLAG_BACKWARD) >= 0;
    if (!ok) {
        LOGE("DeMuxer", "Seek failed");
        if (hls_) {
            if (!is_abort_ && !hls_->cancelled && hls_->onReadError) hls_->onReadError(false);
            return;
        }
    }

    {
        std::lock_guard<std::mutex> listenerLock(listener_mutex_);
        auto audioPacket = std::make_shared<AVPacketData>(nullptr);
        audioPacket->flags |= AVFrameFlag::kFlush;
        if (hls_ && audio_stream_.stream_index >= 0)
            audioPacket->discard_before_pts = av_rescale_q(position, AVRational{1, AV_TIME_BASE},
                format_ctx_ptr_->streams[audio_stream_.stream_index]->time_base);
        listener_ptr_->OnNotifyAudioPacket(audioPacket);

        auto videoPacket = std::make_shared<AVPacketData>(nullptr);
        videoPacket->flags |= AVFrameFlag::kFlush;
        if (hls_)
            videoPacket->discard_before_pts = av_rescale_q(position, AVRational{1, AV_TIME_BASE},
                format_ctx_ptr_->streams[video_stream_.stream_index]->time_base);
        listener_ptr_->OnNotifyVideoPacket(videoPacket);
    }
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