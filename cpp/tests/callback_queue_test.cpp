#include <atomic>
#include <chrono>
#include <future>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "callback_queue.hpp"

namespace {

using namespace std::chrono_literals;
using peerbus::detail::CallbackQueue;

// A job that occupies the callback thread until release() is called.
struct BlockingJob {
    std::promise<void> started;
    std::promise<void> release_signal;
    std::shared_future<void> released = release_signal.get_future().share();

    CallbackQueue::Job job() {
        return [this] {
            started.set_value();
            released.wait();
        };
    }

    bool wait_until_started() {
        return started.get_future().wait_for(10s) == std::future_status::ready;
    }

    void release() { release_signal.set_value(); }
};

TEST(CallbackQueue, RunsJobsInOrder) {
    std::vector<int> order;
    std::promise<void> done;
    CallbackQueue queue(1000);

    for (int i = 0; i < 100; ++i) {
        ASSERT_TRUE(queue.try_post([&order, i] { order.push_back(i); }));
    }
    ASSERT_TRUE(queue.try_post([&done] { done.set_value(); }));
    ASSERT_EQ(done.get_future().wait_for(10s), std::future_status::ready);

    ASSERT_EQ(order.size(), 100u);
    for (int i = 0; i < 100; ++i) {
        EXPECT_EQ(order[i], i);
    }
}

TEST(CallbackQueue, RejectsJobsWhenFull) {
    BlockingJob blocker;
    CallbackQueue queue(1);
    ASSERT_TRUE(queue.try_post(blocker.job()));
    ASSERT_TRUE(blocker.wait_until_started());

    EXPECT_TRUE(queue.try_post([] {}));
    EXPECT_FALSE(queue.try_post([] {}));

    blocker.release();
}

TEST(CallbackQueue, StopDiscardsWaitingJobs) {
    std::atomic<bool> ran{false};
    BlockingJob blocker;
    CallbackQueue queue(1'000'000);
    ASSERT_TRUE(queue.try_post(blocker.job()));
    ASSERT_TRUE(blocker.wait_until_started());

    std::thread stopper([&queue] { queue.stop(); });
    // Posting starts to fail once stop() has taken effect.
    while (queue.try_post([&ran] { ran = true; })) {
        std::this_thread::sleep_for(1ms);
    }
    blocker.release();
    stopper.join();

    EXPECT_FALSE(ran);
    EXPECT_FALSE(queue.try_post([] {}));
}

TEST(CallbackQueue, KnowsItsOwnThread) {
    std::promise<bool> inside;
    CallbackQueue queue(1);
    ASSERT_TRUE(queue.try_post([&] { inside.set_value(queue.on_callback_thread()); }));

    EXPECT_TRUE(inside.get_future().get());
    EXPECT_FALSE(queue.on_callback_thread());
}

}  // namespace
