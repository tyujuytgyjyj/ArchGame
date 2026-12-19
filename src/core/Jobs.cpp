#include "core/Jobs.h"

namespace ag {

JobPool::JobPool(int threads) {
    if (threads < 1) threads = 1;
    for (int i = 0; i < threads; ++i) threads_.emplace_back([this] { run(); });
}

JobPool::~JobPool() {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        stop_ = true;
        queue_.clear();
    }
    cv_.notify_all();
    for (auto& t : threads_) t.join();
}

void JobPool::setInline(bool on) {
    if (on) waitIdle();   // whatever was queued finishes first, in order
    inline_ = on;
}

void JobPool::submit(std::function<void()> fn) {
    if (inline_) {
        fn();
        return;
    }
    {
        std::lock_guard<std::mutex> lk(mtx_);
        queue_.push_back(std::move(fn));
        ++pending_;
    }
    cv_.notify_one();
}

void JobPool::waitIdle() {
    std::unique_lock<std::mutex> lk(mtx_);
    idle_.wait(lk, [this] { return pending_.load() == 0; });
}

void JobPool::run() {
    for (;;) {
        std::function<void()> fn;
        {
            std::unique_lock<std::mutex> lk(mtx_);
            cv_.wait(lk, [this] { return stop_ || !queue_.empty(); });
            if (stop_) return;
            fn = std::move(queue_.front());
            queue_.pop_front();
        }
        fn();
        {
            std::lock_guard<std::mutex> lk(mtx_);
            if (--pending_ == 0) idle_.notify_all();
        }
    }
}

}  // namespace ag
