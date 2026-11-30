#include "SyncNotify.h"

namespace AV {

void SyncNotify::Notify() {
    std::unique_lock<std::mutex> lock(mutex_);
    trigger_ = true;
    cv_.notify_all();
}

bool SyncNotify::Wait(int timeout_milliseconds) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (!trigger_) {
        if (timeout_milliseconds < 0) {
            cv_.wait(lock, [this]() { return trigger_.load(); });
        } else {
            if (!cv_.wait_for(lock, std::chrono::milliseconds(timeout_milliseconds),
                                 [this]() { return trigger_.load(); })) {
                return false;
            }
        }
    }

    Reset();

    return true;
}

void SyncNotify::Reset() { trigger_ = false; }



};