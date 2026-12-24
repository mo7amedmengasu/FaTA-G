#pragma once

#include <chrono>
#include <cstddef>
#include <ctime>

namespace fatag {

enum class ATPGAlgorithm { DAlgorithm, PODEM, FAN, SAT };

struct ATPGConfig {
    std::size_t backtrackLimit = 1000;
    double timeLimitSeconds = 60;
    std::clock_t cpuDeadline = 0; // Zero means no inherited deadline.
    std::chrono::steady_clock::time_point wallDeadline{};
    bool retainFullTrace = false;
};

} // namespace fatag
