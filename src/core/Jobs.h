// Simple worker thread pool for background work (region decoding, meshing,
// collider building). Tasks are std::function; results come back through
// thread-safe queues owned by the systems that submit them.
#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace ag {

class JobPool {
public:
    explicit JobPool(int threads);
    ~JobPool();
    void submit(std::function<void()> fn);
    // Deterministic runs (tests that compare two simulations bit for bit): every job runs at once on
    // the submitting thread, so results reach their queues in submission order, independent of timing.
    void setInline(bool on);
    bool isInline() const { return inline_; }
    int pending() const { return pending_.load(); }
    int threadCount() const { return (int)threads_.size(); }
    void waitIdle();

private:
    void run();
    std::vector<std::thread> threads_;
    std::deque<std::function<void()>> queue_;
    std::mutex mtx_;
    std::condition_variable cv_, idle_;
    std::atomic<int> pending_{0};
    bool stop_ = false;
    bool inline_ = false;
};

// Thread-safe FIFO for passing results back to the main thread.
template <class T>
class SafeQueue {
public:
    void push(T v) { std::lock_guard<std::mutex> lk(m_); q_.push_back(std::move(v)); }
    bool pop(T& out) {
        std::lock_guard<std::mutex> lk(m_);
        if (q_.empty()) return false;
        out = std::move(q_.front());
        q_.pop_front();
        return true;
    }
    size_t size() const { std::lock_guard<std::mutex> lk(m_); return q_.size(); }

private:
    mutable std::mutex m_;
    std::deque<T> q_;
};

}  // namespace ag
