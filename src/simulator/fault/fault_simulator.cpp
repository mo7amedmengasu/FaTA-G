#include "fault_simulator.hpp"

#include "strategies/parallel_fault_strategy.hpp"
#include "strategies/parallel_pattern_strategy.hpp"
#include "strategies/serial_strategy.hpp"

#include <stdexcept>

namespace fatag {

FaultSimulator::FaultSimulator(SimulationMode mode)
{
    switch (mode) {
    case SimulationMode::Serial:
        strategy_ = std::make_unique<SerialStrategy>();
        break;
    case SimulationMode::PPSF:
        strategy_ = std::make_unique<ParallelPatternStrategy>();
        break;
    case SimulationMode::SPPF:
        strategy_ = std::make_unique<ParallelFaultStrategy>();
        break;
    default:
        throw std::invalid_argument("unknown fault simulation mode");
    }
}

SimulationResult FaultSimulator::simulate(const Circuit& circuit, const std::vector<Fault>& faults,
                                          const std::vector<TestPattern>& patterns) const
{
    return strategy_->simulate(circuit, faults, patterns);
}

} // namespace fatag
