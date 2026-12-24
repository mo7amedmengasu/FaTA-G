#pragma once

#include "domain/fault.hpp"
#include "simulation_result.hpp"

#include <vector>

namespace fatag {

class IFaultSimulationStrategy {
public:
    virtual ~IFaultSimulationStrategy() = default;

    virtual SimulationResult simulate(const Circuit& circuit,
                                      const std::vector<Fault>& faults,
                                      const std::vector<TestPattern>& patterns) const = 0;
};

} // namespace fatag
