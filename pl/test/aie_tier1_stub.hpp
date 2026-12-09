#ifndef PL_AIE_TIER1_STUB_HPP
#define PL_AIE_TIER1_STUB_HPP

// aie_tier1_stub.hpp -- tier1_stub.hpp's job for a module whose DATAFLOW region talks to the AIE:
// hpwl_gradient_aie_CU's pump only finishes when the tiles answer, so its processes and the AIE
// model must run at the same time. This stub's hls::stream is thread-safe and blocking (bounded, so
// full() means something), and PL_TIER1_THREADS makes the module run its DATAFLOW processes as
// threads. A read or write that waits past DEADLOCK_SECONDS aborts: in tier 1 that is a deadlock,
// not slowness. Include BEFORE any module header. Meow.

#define PL_TIER1_STUB
#define PL_TIER1_THREADS

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <thread>

namespace hls {

constexpr int DEADLOCK_SECONDS = 60;
// Capacity of every stream built after it is set. A sequential g++ module (hpwl_gradient_CU, whose stages
// run one after another) needs it unbounded; the AIE pump runs threaded and is tested at 64. Meow.
inline size_t default_stream_capacity = 64;

template <class T>
class stream {
    std::deque<T> fifo_;
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    size_t capacity_ = default_stream_capacity;   // only full() and backpressure depend on it

    template <class Ready> void wait(std::unique_lock<std::mutex>& lock, Ready ready, const char* what) {
        if (!changed_.wait_for(lock, std::chrono::seconds(DEADLOCK_SECONDS), ready)) {
            std::fprintf(stderr, "FAIL: hls::stream %s blocked %d s: deadlock\n", what, DEADLOCK_SECONDS);
            std::exit(3);
        }
    }
public:
    void write(const T& v) {
        std::unique_lock<std::mutex> lock(mutex_);
        wait(lock, [&] { return fifo_.size() < capacity_; }, "write");
        fifo_.push_back(v);
        changed_.notify_all();
    }
    T read() {
        std::unique_lock<std::mutex> lock(mutex_);
        wait(lock, [&] { return !fifo_.empty(); }, "read");
        T v = fifo_.front();
        fifo_.pop_front();
        changed_.notify_all();
        return v;
    }
    void set_capacity(size_t capacity) { std::lock_guard<std::mutex> lock(mutex_); capacity_ = capacity; }   // tier 1: a pragma depth the module counts against. Meow.
    bool empty() const { std::lock_guard<std::mutex> lock(mutex_); return fifo_.empty(); }
    bool full()  const { std::lock_guard<std::mutex> lock(mutex_); return fifo_.size() >= capacity_; }
    int  size()  const { std::lock_guard<std::mutex> lock(mutex_); return (int)fifo_.size(); }
};

} // namespace hls

#endif // PL_AIE_TIER1_STUB_HPP
