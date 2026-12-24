#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace fatag {

struct TestPattern {
    std::string bits; // PI declaration order; each bit is 0, 1, x, or X.
};

struct SimulationResult {
    std::vector<std::vector<std::size_t>> detectedByPattern; // Original fault indices.
    std::vector<std::size_t> detectedFaults; // Unique, in original fault-list order.
    std::vector<std::size_t> undetectedFaults; // Not proven untestable.
    std::size_t totalFaults = 0;
    std::optional<double> faultCoveragePercent; // N/A when there are no faults.
};

} // namespace fatag
