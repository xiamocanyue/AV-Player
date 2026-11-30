#pragma once 

#include <atomic>
#include <condition_variable>
#include <mutex>

namespace AV {

class SyncNotify {
public: 
    SyncNotify() = default;
    ~SyncNotify() = default;

    void Notify();
    bool Wait(int timeout_milliseconds = -1);
    void Reset();


private:
    std::mutex mutex_;
    std::condition_variable cv_;
    std::atomic<bool> trigger_{false};

};

}