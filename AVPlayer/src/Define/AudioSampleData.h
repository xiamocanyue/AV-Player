#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "FrameFlag.h"

namespace AV {

struct AudioSampleData {
    int flags{0};              ///< 标志位
    unsigned int channels{0};  ///< 通道数
    unsigned int sample_rate{0};  ///< 采样率
    // ESampleFormat sampleFormat; ///< 统一使用16位整数

    int64_t pts{0};            ///< 显示时间戳
    int64_t duration{0};       ///< 持续时间
    int32_t timebase_num{1};   ///< 时间基数分子
    int32_t timebase_den{1};   ///< 时间基数分母

    std::vector<int16_t> pcm_data;  ///< 存储PCM数据的向量
    size_t offset{0};               ///< 当前PCM数据的偏移量

    std::weak_ptr<std::function<void()>> release_callback_ptr;  ///< 释放的回调函数

    float GetTimeStamp() const {
        return timebase_den > 0 ? (pts * 1.0f * timebase_num / timebase_den) : 0.0f;
    }

    double GetTimeStampSec() const {
        return timebase_den > 0 ? (static_cast<double>(pts) * timebase_num / timebase_den) : 0.0;
    }

    virtual ~AudioSampleData() {
        if (auto release_callback = release_callback_ptr.lock()) {
            (*release_callback)();
        }
    }
};

};
