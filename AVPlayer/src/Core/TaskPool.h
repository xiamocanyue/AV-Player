#pragma once 

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <queue>
#include <thread>

namespace AV {

class TaskPool {
public:
    TaskPool();
    ~TaskPool();
    void SubmitTask(std::function<void()> task);

private:
    void WorkTask();

private:
    std::thread work_thread_;
    std::queue<std::function<void()>> tasks_queue_;
    std::condition_variable task_cv_;
    std::mutex task_mutex_;
    std::atomic<bool> stop_flag_{false};
};

};