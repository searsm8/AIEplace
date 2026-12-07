// card_bench.hpp -- the [4] bench step shared by geert_card and efield_card: runtime and the windows for energy.
//
// With LOOP_S > 0, after the checks: launches back to back for LOOP_S seconds on what the last checked launch left on
// the card (nothing is copied or checked in the loop), then holds the xclbin for IDLE_S seconds (default 3) with
// nothing launched. Prints one [bench] line: per-launch kernel time (start to done, host clock), the last checked
// launch's host<->card copy times, and the loop and idle windows in epoch ms. pl/card/report.py lines those windows up
// with the power samples pl/card/run.sh takes, so energy per solve = mean loop power x median launch time. Meow.
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

namespace card_bench {

inline long long epoch_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

inline double env_seconds(const char* name, double fallback) {
    const char* value = std::getenv(name);
    return value ? std::atof(value) : fallback;
}

// launch(ms) runs the kernel once on the data already on the card and returns false if it did not finish. Meow.
template <class Launch>
bool run(Launch launch, double copy_to_card_ms, double copy_from_card_ms) {
    const double loop_s = env_seconds("LOOP_S", 0);
    if (loop_s <= 0) return true;
    const double idle_s = env_seconds("IDLE_S", 3);

    std::vector<double> times;
    const long long loop_start = epoch_ms();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(loop_s);
    do {
        double ms = 0;
        if (!launch(ms)) {
            printf("FAIL [4] bench: launch %zu did not finish\n", times.size());
            return false;
        }
        times.push_back(ms);
    } while (std::chrono::steady_clock::now() < deadline);
    const long long loop_end = epoch_ms();
    std::this_thread::sleep_for(std::chrono::duration<double>(idle_s));
    const long long idle_end = epoch_ms();

    std::sort(times.begin(), times.end());
    printf("[bench] launches %zu, kernel ms median %.4f min %.4f max %.4f, copy ms to card %.3f from card %.3f, "
           "loop epoch_ms %lld %lld, idle epoch_ms %lld %lld\n",
           times.size(), times[times.size() / 2], times.front(), times.back(), copy_to_card_ms, copy_from_card_ms,
           loop_start, loop_end, loop_end, idle_end);
    return true;
}

} // namespace card_bench
