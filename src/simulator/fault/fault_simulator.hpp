#pragma once

#include "fault_simulation_strategy.hpp"

#include <memory>

namespace fatag {

enum class SimulationMode { Serial, PPSF, SPPF };

class FaultSimulator {
public:
    explicit FaultSimulator(SimulationMode mode);

    SimulationResult simulate(const Circuit& circuit, const std::vector<Fault>& faults,
                              const std::vector<TestPattern>& patterns) const;

private:
    std::unique_ptr<IFaultSimulationStrategy> strategy_;
};

} // namespace fatag
