#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "Log.h"

#include "FrameFlag.h"
#include "GLContext.h"

namespace AV {

struct GLTextureSlot;

struct VideoFrameData {
    int flags{0};                   ///< 标志位
    unsigned int width{0};          ///< 视频帧的宽度
    unsigned int height{0};         ///< 视频帧的高度
    int64_t pts{0};                 ///< 显示时间戳
    int64_t duration{0};            ///< 持续时间
    int32_t timebase_num{1};        ///< 时间基数的分子
    int32_t timebase_den{1};        ///< 时间基数的分母
    std::shared_ptr<uint8_t> data_ptr;  ///< RGBA 数据（CPU 路径），为了简化代码，统一使用 RGBA 数据
    unsigned int texture_id{0};         ///< OpenGL 纹理 ID（池化路径下由 texture_slot 管理生命周期）
    std::shared_ptr<GLTextureSlot> texture_slot;  ///< 池化纹理与 GLsync 句柄（析构时自动归还纹理池，无 GL 调用）
    std::weak_ptr<std::function<void()>> release_callback_ptr;  ///< 释放的回调函数

    // GPU 硬件帧（AV_PIX_FMT_CUDA 的 AVFrame*，自定义删除器）。非空时 data 为空，
    // 由 VideoPipeline 通过 CUDA-GL 互操作直接上屏，避免 GPU→CPU→GPU 往返拷贝。
    std::shared_ptr<void> hardware_frame;
    int pix_format{0};  ///< 0 表示 CPU RGBA；否则为 AV_PIX_FMT_* 像素格式

    bool IsHardwareFrame() const { return hardware_frame != nullptr; }

    virtual ~VideoFrameData() {
        // 仅当纹理不由纹理池托管（例如 Display 回退上传的临时纹理）时才兜底释放
        if (!texture_slot && texture_id > 0) {
            glDeleteTextures(1, &texture_id);
        }
        texture_id = 0;
        texture_slot.reset();    // 归还纹理槽至 GLTexturePool（纯内存操作，线程安全）
        hardware_frame.reset();  // 先归还硬件帧（解码器 surface pool），再释放管线配额
        if (auto release_callback = release_callback_ptr.lock()) {
            (*release_callback)();
        }
    }

    float GetTimeStamp() const {
        return timebase_den > 0 ? (pts * 1.0f * timebase_num / timebase_den) : 0.0f;
    }

    double GetTimeStampSec() const {
        return timebase_den > 0 ? (static_cast<double>(pts) * timebase_num / timebase_den) : 0.0;
    }
};

};
