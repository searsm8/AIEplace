// fft_CU_test -- fft_CU (pl/src/modules/fft_CU.hpp) against a naive double-precision DFT, for every N = 2^8 .. 2^12.
//
// Each N runs one fft_CU call of five frames back to back (random, impulse at 0, impulse at n0, complex tone at k0,
// real cosine at k1), then a second call of one random frame: the reorder buffer and delay lines carry state across
// calls, and the frames inside a call share them. Checks, each one fails the run:
//   - every twiddle ROM entry equals (float)cos / (float)-sin of 2 pi i / M, bit for bit;
//   - rel_rms(got, DFT) <= REL_RMS_BOUND per frame, rel_rms = sqrt(sum |got - want|^2 / sum |want|^2);
//   - exactly frames * N samples come out and the input stream is drained.
// REL_RMS_BOUND = 1e-6. Observed worst 2026-12-10: see the [info] line the run prints (1.25e-7 at N = 4096,
// random input). A real indexing or twiddle bug is order 1, so the bound has margin both ways. Meow.

#include "modules/fft_CU.hpp"

#include <cmath>
#include <complex>
#include <cstdio>
#include <random>
#include <vector>

using plalgo::fft::cfloat;
using cdouble = std::complex<double>;

static const double REL_RMS_BOUND = 1e-6;
static int failures = 0;
static double worst_rel_rms = 0;

static std::vector<cdouble> dft(const std::vector<cdouble>& x) {
    const int n = (int)x.size();
    std::vector<cdouble> c(n);
    for (int m = 0; m < n; m++) c[m] = std::polar(1.0, -2 * M_PI * m / n);   // exact angle, product index mod n
    std::vector<cdouble> X(n);
    for (int k = 0; k < n; k++) {
        cdouble sum = 0;
        for (int i = 0; i < n; i++) sum += x[i] * c[(long)i * k % n];
        X[k] = sum;
    }
    return X;
}

template <int LOG2M>
static void check_rom() {
    using Rom = plalgo::fft::TwiddleRom<LOG2M>;
    const int m = 1 << LOG2M;
    int bad = 0;
    for (int i = 0; i < Rom::SIZE; i++)
        if (Rom::re(i) != (float)std::cos(2 * M_PI * i / m) || Rom::im(i) != (float)-std::sin(2 * M_PI * i / m)) bad++;
    if (Rom::SIZE != 3 * m / 4 || bad) {
        std::printf("FAIL twiddle ROM M=%d: size %d, %d entries off\n", m, Rom::SIZE, bad);
        failures++;
    }
}

template <int LOG2M>
static void check_roms() {
    check_rom<LOG2M>();
    if constexpr (LOG2M < plalgo::fft::TWIDDLE_LOG2M_MAX) check_roms<LOG2M + 1>();
}

template <int LOG2N>
static void run_call(const std::vector<std::vector<cdouble>>& frames, const char* const* names) {
    const int n = 1 << LOG2N;
    hls::stream<cfloat> in, out;
    for (const auto& frame : frames)
        for (const cdouble& v : frame) in.write(cfloat{(float)v.real(), (float)v.imag()});
    plalgo::fft::fft_CU<LOG2N>(in, out, (int)frames.size());

    for (size_t f = 0; f < frames.size(); f++) {
        // The reference transforms the float-rounded input, so only the FFT's own error is measured. Meow.
        std::vector<cdouble> x(n);
        for (int i = 0; i < n; i++) x[i] = {(float)frames[f][i].real(), (float)frames[f][i].imag()};
        const std::vector<cdouble> want = dft(x);
        double err = 0, ref = 0;
        for (int k = 0; k < n; k++) {
            if (out.empty()) { std::printf("FAIL N=%d %s: output ends at sample %d\n", n, names[f], k); failures++; return; }
            const cfloat got = out.read();
            err += std::norm(cdouble(got.re, got.im) - want[k]);
            ref += std::norm(want[k]);
        }
        const double rel_rms = std::sqrt(err / ref);
        if (rel_rms > worst_rel_rms) worst_rel_rms = rel_rms;
        const bool pass = rel_rms <= REL_RMS_BOUND;
        if (!pass) failures++;
        std::printf("%s N=%-5d %-10s rel_rms=%.3e\n", pass ? "ok  " : "FAIL", n, names[f], rel_rms);
    }
    if (!out.empty() || !in.empty()) {
        std::printf("FAIL N=%d: %d samples left on the output, %d unread on the input\n", n, (int)out.size(), (int)in.size());
        failures++;
    }
}

template <int LOG2N>
static void check_n(std::mt19937& rng) {
    const int n = 1 << LOG2N;
    std::uniform_real_distribution<double> uniform(-1.0, 1.0);
    auto random_frame = [&] {
        std::vector<cdouble> x(n);
        for (auto& v : x) v = {uniform(rng), uniform(rng)};
        return x;
    };
    const int n0 = 37 % n, k0 = 5 * n / 16 + 3, k1 = n / 3;
    std::vector<cdouble> impulse0(n, 0.0), impulse_n0(n, 0.0), tone(n), cosine(n);
    impulse0[0] = 1.0;
    impulse_n0[n0] = {0.5, -2.0};
    for (int i = 0; i < n; i++) {
        tone[i] = std::polar(1.0, 2 * M_PI * ((long)k0 * i % n) / n);
        cosine[i] = std::cos(2 * M_PI * ((long)k1 * i % n) / n);
    }
    const char* call1_names[] = {"random", "impulse0", "impulse_n0", "tone", "cosine"};
    run_call<LOG2N>({random_frame(), impulse0, impulse_n0, tone, cosine}, call1_names);
    const char* call2_names[] = {"random_2"};
    run_call<LOG2N>({random_frame()}, call2_names);
}

int main() {
    check_roms<plalgo::fft::TWIDDLE_LOG2M_MIN>();
    std::mt19937 rng(20261210);
    check_n<8>(rng);
    check_n<9>(rng);
    check_n<10>(rng);
    check_n<11>(rng);
    check_n<12>(rng);
    std::printf("[info] worst rel_rms %.3e, bound %.1e\n", worst_rel_rms, REL_RMS_BOUND);
    if (failures) { std::printf("FAIL: fft_CU_test, %d failures\n", failures); return 1; }
    std::printf("PASS: fft_CU_test, N = 2^8 .. 2^12\n");
    return 0;
}
