//
// Copyright (c) 2024 Yellow. All rights reserved.
//

#include "MuxerImpl.h"

#include "Log.h"

namespace AV {

static const char* kMuxerTag = "MuxerImpl";

Muxer* Muxer::Create() { return new MuxerImpl(); }

MuxerImpl::~MuxerImpl() {
    if (format_ctx_) {
        av_write_trailer(format_ctx_);
        avio_closep(&format_ctx_->pb);
        avformat_free_context(format_ctx_);
        format_ctx_ = nullptr;
    }
}

bool MuxerImpl::Configure(const std::string& outputFilePath, FileWriterParameter& parameters, int flags) {
    std::lock_guard<std::mutex> lock(muxer_mutex_);

    // 创建输出上下文
    if (avformat_alloc_output_context2(&format_ctx_, nullptr, "mp4", outputFilePath.c_str()) < 0) {
        LOGE(kMuxerTag, "Could not create output context");
        return false;
    }

    // 添加音频流
    audio_stream_.av_stream = avformat_new_stream(format_ctx_, nullptr);
    if (!audio_stream_.av_stream) {
        LOGE(kMuxerTag, "Failed to create audio stream");
        return false;
    }

    // 设置音频流参数
    const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_AAC);
    if (codec) {
        AVCodecContext* codecContext = avcodec_alloc_context3(codec);
        if (codecContext) {
            codecContext->sample_rate = parameters.sample_rate;
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 28, 100)
            av_channel_layout_default(&codecContext->ch_layout, parameters.channels);
#else
            codecContext->channel_layout = av_get_default_channel_layout(parameters.channels);
            codecContext->channels = parameters.channels;
#endif
            codecContext->sample_fmt = AV_SAMPLE_FMT_FLTP;
            codecContext->bit_rate = 128000;
            codecContext->frame_size = 1024;

            if (avcodec_open2(codecContext, codec, nullptr) == 0) {
                avcodec_parameters_from_context(audio_stream_.av_stream->codecpar, codecContext);
            }
            avcodec_free_context(&codecContext);
        }
    }

    // 添加视频流
    video_stream_.av_stream = avformat_new_stream(format_ctx_, nullptr);
    if (!video_stream_.av_stream) {
        LOGE(kMuxerTag, "Failed to create video stream");
        return false;
    }

    // 设置视频流参数
    codec = avcodec_find_encoder(AV_CODEC_ID_H264);
    if (codec) {
        AVCodecContext* codecContext = avcodec_alloc_context3(codec);
        if (codecContext) {
            codecContext->bit_rate = parameters.width * parameters.height * 4;
            codecContext->width = parameters.width;
            codecContext->height = parameters.height;
            codecContext->time_base = {1, parameters.fps};
            codecContext->framerate = {parameters.fps, 1};
            codecContext->gop_size = 30;
            codecContext->max_b_frames = 1;
            codecContext->pix_fmt = AV_PIX_FMT_YUV420P;
            if (avcodec_open2(codecContext, codec, nullptr) == 0) {
                avcodec_parameters_from_context(video_stream_.av_stream->codecpar, codecContext);
            }
            avcodec_free_context(&codecContext);
        }
    }

    // 打开输出文件
    if (!(format_ctx_->oformat->flags & AVFMT_NOFILE)) {
        if (avio_open(&format_ctx_->pb, outputFilePath.c_str(), AVIO_FLAG_WRITE) < 0) {
            LOGE(kMuxerTag, "Could not open output file");
            return false;
        }
    }

    // 写文件头
    AVDictionary* movOpt = nullptr;
    av_dict_set(&movOpt, "movflags", "faststart", 0);
    auto ret = avformat_write_header(format_ctx_, &movOpt);
    if (ret < 0) {
        char errbuf[128];
        av_strerror(ret, errbuf, sizeof(errbuf));
        LOGE(kMuxerTag, "Error occurred when opening output file: %s", errbuf);
        return false;
    }

    return true;
}

void MuxerImpl::NotifyAudioPacket(std::shared_ptr<AVPacketData> packet) {
    if (!packet || !packet->av_packet_ptr) return;

    std::lock_guard<std::mutex> lock(muxer_mutex_);
    if (audio_stream_.av_stream && !audio_stream_.is_finished) {
        auto avPacket = packet->av_packet_ptr;
        avPacket->stream_index = audio_stream_.av_stream->index;
        avPacket->pts = av_rescale_q(avPacket->pts, packet->time_base, audio_stream_.av_stream->time_base);
        avPacket->dts = av_rescale_q(avPacket->dts, packet->time_base, audio_stream_.av_stream->time_base);
        avPacket->duration = av_rescale_q(avPacket->duration, packet->time_base, audio_stream_.av_stream->time_base);
        audio_stream_.packet_queue.push_back(packet);
        WriteInterleavedPackets();
    }
}

void MuxerImpl::NotifyVideoPacket(std::shared_ptr<AVPacketData> packet) {
    if (!packet || !packet->av_packet_ptr) return;

    std::lock_guard<std::mutex> lock(muxer_mutex_);
    if (video_stream_.av_stream && !video_stream_.is_finished) {
        auto avPacket = packet->av_packet_ptr;
        avPacket->stream_index = video_stream_.av_stream->index;
        avPacket->pts = av_rescale_q(avPacket->pts, packet->time_base, video_stream_.av_stream->time_base);
        avPacket->dts = av_rescale_q(avPacket->dts, packet->time_base, video_stream_.av_stream->time_base);
        avPacket->duration = av_rescale_q(avPacket->duration, packet->time_base, video_stream_.av_stream->time_base);
        video_stream_.packet_queue.push_back(packet);
        WriteInterleavedPackets();
    }
}

void MuxerImpl::WriteInterleavedPackets() {
    while (!audio_stream_.packet_queue.empty() && !video_stream_.packet_queue.empty()) {
        auto audioPacket = audio_stream_.packet_queue.front();
        auto videoPacket = video_stream_.packet_queue.front();

        // 分别使用每个包的时间基
        double audioTime = audioPacket->av_packet_ptr->pts * av_q2d(audio_stream_.av_stream->time_base);
        double videoTime = videoPacket->av_packet_ptr->pts * av_q2d(video_stream_.av_stream->time_base);
        LOGI(kMuxerTag, "audioTime: %f, videoTime: %f", audioTime, videoTime);

        if (audioTime <= videoTime) {
            audio_stream_.packet_queue.pop_front();
            av_interleaved_write_frame(format_ctx_, audioPacket->av_packet_ptr);
            av_packet_unref(audioPacket->av_packet_ptr);  // 释放写入后的包
        } else {
            video_stream_.packet_queue.pop_front();
            av_interleaved_write_frame(format_ctx_, videoPacket->av_packet_ptr);
            av_packet_unref(videoPacket->av_packet_ptr);  // 释放写入后的包
        }
    }
}

void MuxerImpl::NotifyAudioFinished() {
    LOGI(kMuxerTag, "NotifyAudioFinished");
    std::lock_guard<std::mutex> lock(muxer_mutex_);
    audio_stream_.is_finished = true;
}

void MuxerImpl::NotifyVideoFinished() {
    LOGI(kMuxerTag, "NotifyVideoFinished");
    std::lock_guard<std::mutex> lock(muxer_mutex_);
    video_stream_.is_finished = true;
}

}  // namespace AV
