#ifndef PL_TIER1_STUB_HPP
#define PL_TIER1_STUB_HPP

// From vck5000/test/tier1_stub.hpp @ 41f2193 (#45); the vck5000 copy is read-only legacy. Meow.

// tier1_stub.hpp -- lets a pure-g++ tier-1 harness #include the real pl_algo modules whose
// dependency chain reaches formats.hpp's HLS transport headers (ap_int.h / hls_stream.h /
// ap_axi_sdata.h). Those headers do not exist outside Vitis, so this defines PL_TIER1_STUB --
// which formats.hpp reads to guard the HLS includes and the axis_t/beat_t typedefs out -- and
// supplies trivial stand-ins for the only HLS surface a module's *host-facing* signature exposes.
//
// Today that surface is hls::stream<T> (iteration_update's v_{k+1} channel) and the read side of
// hls::burst_maxi<T> (hpwl_gradient_CU's two records ports; Meow.). A FIFO
// backed by std::deque reproduces its blocking read/write semantics for a single-threaded
// harness: the producer writes the whole stream, then the consumer reads it. axis_t / beat_t are
// NOT provided -- no tier-1 module references them; a harness that ever needs one adds it here.
//
// Include this BEFORE any module header, so the #define lands before formats.hpp is parsed. Meow.

#define PL_TIER1_STUB

#include <cstdio>
#include <cstdlib>
#include <deque>
#include <utility>

namespace hls {

template <class T>
class stream {
    std::deque<T> fifo_;
public:
    void write(const T& v) { fifo_.push_back(v); }
    T    read()            { T v = fifo_.front(); fifo_.pop_front(); return v; }
    bool read_nb(T& v)     { if (fifo_.empty()) return false; v = read(); return true; }
    bool empty() const     { return fifo_.empty(); }
    bool full()  const     { return false; }
    int  size()  const     { return (int)fifo_.size(); }
};

// hls::burst_maxi's read side. Unlike Vitis's model, the request queue belongs to the object, not to the
// pointer, so two ports on one buffer (record_fetch.hpp) keep separate queues. read() fails loudly on a
// read with no request outstanding: the same contract the hardware has. Meow.
template <class T>
class burst_maxi {
    const T* base_;   // read side only, so a const buffer will do
    std::deque<std::pair<size_t, unsigned>> requests_;
    unsigned done_ = 0;
public:
    burst_maxi(const T* base) : base_(base) {}
    void read_request(size_t offset, unsigned len) {
        if (len == 0) { std::fprintf(stderr, "burst_maxi: zero-length request\n"); std::abort(); }
        requests_.push_back({offset, len});
    }
    T read() {
        if (requests_.empty()) { std::fprintf(stderr, "burst_maxi: read without a request\n"); std::abort(); }
        const T value = base_[requests_.front().first + done_];
        if (++done_ == requests_.front().second) { done_ = 0; requests_.pop_front(); }
        return value;
    }
};

} // namespace hls

#endif // PL_TIER1_STUB_HPP
