#pragma once
#include <stdint.h>
struct VisibleFps {
    uint64_t start_ns = 0;
    uint64_t intervals = 0;
    double value = 0.0;
    void presented(uint64_t now_ns) {
        if (!start_ns) { start_ns = now_ns; return; }
        ++intervals;
        const uint64_t elapsed = now_ns - start_ns;
        if (elapsed >= 1000000000ull) {
            value = static_cast<double>(intervals) * 1000000000.0 / static_cast<double>(elapsed);
            start_ns = now_ns;
            intervals = 0;
        }
    }
};
