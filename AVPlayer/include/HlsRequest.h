#pragma once

#include <atomic>
#include <functional>

namespace AV {

// 从打开清单到最后一次读包共享同一个取消标记。回调在解封装线程执行。
struct HlsRequest {
    std::atomic<bool> cancelled{false};
    std::function<void()> onReadError;
};

} // namespace AV
