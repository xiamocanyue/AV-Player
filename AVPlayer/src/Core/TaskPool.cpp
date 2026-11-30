#include "TaskPool.h"

namespace AV {

TaskPool::TaskPool() {
    work_thread_ = std::thread([this]() { this->WorkTask(); });
}

TaskPool::~TaskPool() {
    // 终止任务并等待线程退出
    {
        std::unique_lock<std::mutex> lock(task_mutex_);
        stop_flag_ = true;
    }
    task_cv_.notify_all();
    if (work_thread_.joinable()) {
        work_thread_.join();
    }
}

void TaskPool::SubmitTask(std::function<void()> task) {
    {
        std::unique_lock<std::mutex> lock(task_mutex_);
        tasks_queue_.push(task);
    }
    task_cv_.notify_one();
}

void TaskPool::WorkTask() {
    while (true) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(task_mutex_);
            task_cv_.wait(lock, [this]() { return !tasks_queue_.empty() || stop_flag_; });

            if (stop_flag_ && tasks_queue_.empty()) {
                break;
            }

            task = tasks_queue_.front();
            tasks_queue_.pop();
        }
        task();
    }
}


};