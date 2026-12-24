#pragma once
#include "atpg_config.hpp"
#include "atpg_result.hpp"
#include "fault/fault_collapser.hpp"
#include "simulator/fault/fault_simulator.hpp"
#include <cstdint>
#include <vector>
namespace fatag {

enum class FillMode { Random, Zero };
enum class FaultOrder { Automatic, Original, OutputFirst };
struct ATPGRunConfig {
    ATPGAlgorithm algorithm = ATPGAlgorithm::PODEM;
    SimulationMode simulation = SimulationMode::SPPF;
    CollapseMode collapse = CollapseMode::Equivalence;
    bool collapseNone = false;
    FillMode fill = FillMode::Random;
    FaultOrder faultOrder = FaultOrder::Automatic;
    std::uint32_t seed = 1;
    std::size_t backtrackLimit = 1000;
    double timeLimitSeconds = 60;
    bool faultDropping = true;
    // Retry a fault the structural search abandoned with the complete SAT
    // engine, so an aborted fault is resolved rather than merely reported.
    bool satFallback = true;
};

struct ATPGRunResult {
    std::vector<Fault> uncollapsedFaults;
    std::vector<Fault> evaluatedFaults;
    std::vector<FaultStatus> status;
    std::vector<FaultATPGResult> faultResults; // One search record per evaluated fault.
    std::vector<TestPattern> vectors;
    SimulationResult simulation;
    std::size_t patternsBeforeCompaction = 0;
    std::size_t decisions = 0;
    std::size_t backtracks = 0;
    double cpuSeconds = 0;
    double wallSeconds = 0;
    // True when the run stopped on the wall or CPU budget rather than on the
    // backtrack limit. Results are only reproducible across machines when this
    // is false, so it is reported rather than left implicit.
    bool budgetExhausted = false;
};

class ATPGEngine {
public:
    static ATPGRunResult run(const Circuit& circuit, const ATPGRunConfig& config,
                             const std::vector<TestPattern>& seedPatterns = {},
                             bool faultsimOnly = false);
};
} // namespace fatag
