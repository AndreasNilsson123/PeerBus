#pragma once

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

namespace peerbus::detail {

// Runs jobs one at a time, in the order posted, on its own thread.
class CallbackQueue {
public:
    // A job must not throw.
    using Job = std::function<void()>;

    // At most `capacity` jobs wait, not counting the one running.
    explicit CallbackQueue(std::size_t capacity);
    ~CallbackQueue();

    CallbackQueue(const CallbackQueue&) = delete;
    CallbackQueue& operator=(const CallbackQueue&) = delete;

    // Returns false if the queue is full or stopped.
    bool try_post(Job job);

    // Finishes the running job, discards the waiting ones and ends the thread.
    // Must not be called from a job.
    void stop();

    bool on_callback_thread() const;

private:
    void run();

    const std::size_t capacity_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<Job> jobs_;
    bool stopped_ = false;
    std::thread thread_;
    std::thread::id thread_id_;
};

}  // namespace peerbus::detail
