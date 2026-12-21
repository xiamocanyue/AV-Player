#pragma once

#include <atomic>
#include <functional>

namespace AV {

// 从打开清单到最后一次读包共享同一个取消标记。回调在解封装线程执行。
struct HlsRequest {
    std::atomic<bool> cancelled{false};
    // 打开线程结束后交给解封装线程使用，重开时保留剩余重试次数。
    int retries{0};
    enum class Failure { None, NotFound, Timeout, Network };
    Failure failure{Failure::None};
    std::function<void(int attempt, int delaySeconds)> onRetry;
    std::function<void(bool reconnect)> onReadError;
};

} // namespace AV
