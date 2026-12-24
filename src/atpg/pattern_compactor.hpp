#pragma once
#include "simulator/fault/simulation_result.hpp"
#include <vector>
namespace fatag {
class PatternCompactor {
public:
    // Retains the complete detected-fault set; keeps original pattern order.
    static std::vector<TestPattern> compact(const std::vector<TestPattern>& patterns,
                                             const SimulationResult& simulation);
};
} // namespace fatag
