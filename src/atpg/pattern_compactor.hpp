#pragma once
#include "simulator/fault/simulation_result.hpp"
#include <cstddef>
#include <vector>
namespace fatag {
class PatternCompactor {
public:
    // Retains the complete detected-fault set; keeps original pattern order.
    static std::vector<TestPattern> compact(const std::vector<TestPattern>& patterns,
                                             const SimulationResult& simulation);

    // The indices the same reverse pass keeps. Which faults a vector detects
    // does not depend on the other vectors in the set, so a caller holding the
    // uncompacted table can restrict it to these rows instead of simulating the
    // compacted set again.
    static std::vector<std::size_t> keptIndices(const SimulationResult& simulation);
};
} // namespace fatag
