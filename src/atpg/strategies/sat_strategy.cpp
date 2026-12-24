#include "sat_strategy.hpp"

#include "atpg/sat/miter.hpp"

#include <algorithm>
#include <chrono>

namespace fatag {

FaultATPGResult SATStrategy::generate(const Circuit& circuit, const Fault& fault,
                                      const ATPGConfig& config) const
{
    const auto started = std::chrono::steady_clock::now();
    FaultATPGResult result;
    result.attempted = true;

    // The backtrack limit is the user's effort knob; conflicts are the search
    // steps a CDCL solver spends, and are cheaper individually than a
    // structural backtrack, so the budget is scaled up.
    const std::size_t budget = std::max<std::size_t>(10000, config.backtrackLimit * 10);
    const sat::MiterResult miter = sat::solveMiter(circuit, fault, budget);
    result.satConflicts = miter.conflicts;

    switch (miter.verdict) {
    case sat::Verdict::Testable:
        result.status = FaultStatus::Detected;
        result.cube.bits = miter.cube;
        result.reason = "satisfying assignment of the fault miter";
        break;
    case sat::Verdict::Redundant:
        result.status = FaultStatus::Undetectable;
        result.reason = "fault miter is unsatisfiable";
        break;
    case sat::Verdict::Unknown:
        result.status = FaultStatus::Aborted;
        result.reason = "SAT conflict budget";
        break;
    }
    result.seconds = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - started).count();
    return result;
}

} // namespace fatag
