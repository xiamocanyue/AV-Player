#pragma once 

#include <functional>
#include <memory>

#include "FrameFlag.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/rational.h>
}

struct AVPacket;

namespace AV {

struct AVPacketData {
    int64_t discard_before_pts{AV_NOPTS_VALUE}; // Seek 的 Flush 包携带对应流的预解码截止点
    int flags{0};              //标志位
    struct AVPacket* av_packet_ptr{nullptr};  //指向FFmpeg的AVPacket指针
    AVRational time_base{0, 0};   //时间基，表示每一个刻度的长度，是一个分数，num分子，den分母
    std::weak_ptr<std::function<void()>> release_callback_ptr;  //释放的回调函数
    
    explicit AVPacketData(struct AVPacket* av_packet) : av_packet_ptr(av_packet) {}
    virtual ~AVPacketData() {
        if (av_packet_ptr) av_packet_free(&av_packet_ptr);
        if (auto release_callback = release_callback_ptr.lock()) {
            (*release_callback)();
        }
    }

    float GetTimeStamp() const {
        return av_packet_ptr ? av_packet_ptr->pts * 1.0f * time_base.num / time_base.den : -0.1f;
    }
};

};