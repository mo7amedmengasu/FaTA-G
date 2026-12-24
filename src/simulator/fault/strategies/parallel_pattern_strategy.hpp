#pragma once

#include "simulator/fault/fault_simulation_strategy.hpp"

namespace fatag {

class ParallelPatternStrategy final : public IFaultSimulationStrategy {
public:
    SimulationResult simulate(const Circuit& circuit, const std::vector<Fault>& faults,
                              const std::vector<TestPattern>& patterns) const override;
};

} // namespace fatag
