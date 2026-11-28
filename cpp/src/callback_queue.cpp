#include "callback_queue.hpp"

#include <utility>

namespace peerbus::detail {

CallbackQueue::CallbackQueue(std::size_t capacity) : capacity_(capacity) {
    // Started here, once every other member exists.
    thread_ = std::thread([this] { run(); });
    thread_id_ = thread_.get_id();
}

CallbackQueue::~CallbackQueue() {
    stop();
}

bool CallbackQueue::try_post(Job job) {
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (stopped_ || jobs_.size() >= capacity_) {
            return false;
        }
        jobs_.push_back(std::move(job));
    }
    changed_.notify_one();
    return true;
}

void CallbackQueue::stop() {
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        stopped_ = true;
    }
    changed_.notify_all();
    if (thread_.joinable()) {
        thread_.join();
    }
    const std::lock_guard<std::mutex> lock(mutex_);
    jobs_.clear();
}

bool CallbackQueue::on_callback_thread() const {
    return std::this_thread::get_id() == thread_id_;
}

void CallbackQueue::run() {
    while (true) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            changed_.wait(lock, [this] { return stopped_ || !jobs_.empty(); });
            if (stopped_) {
                return;
            }
            job = std::move(jobs_.front());
            jobs_.pop_front();
        }
        job();
    }
}

}  // namespace peerbus::detail
