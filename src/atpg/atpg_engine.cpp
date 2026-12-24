#include "atpg_engine.hpp"
#include "pattern_compactor.hpp"
#include "strategies/d_algorithm_strategy.hpp"
#include "strategies/fan_strategy.hpp"
#include "strategies/podem_strategy.hpp"
#include "strategies/sat_strategy.hpp"
#include "fault/fault_generator.hpp"
#include "simulator/fault/simulation_core.hpp"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <numeric>
#include <random>
#include <stdexcept>

namespace fatag {
namespace {
TestPattern fill(TestPattern pattern, FillMode mode, std::minstd_rand& random)
{
    for (char& bit : pattern.bits) {
        if (bit == 'X' || bit == 'x') bit = mode == FillMode::Zero ? '0' :
                                            (random() & 1U ? '1' : '0');
    }
    return pattern;
}

std::vector<std::size_t> faultOrder(const Circuit& circuit,
                                    const std::vector<Fault>& faults,
                                    FaultOrder mode)
{
    std::vector<std::size_t> order(faults.size());
    std::iota(order.begin(), order.end(), 0);
    if (mode == FaultOrder::Original) return order;
    const std::size_t infinity = circuit.nets.size() + circuit.gates.size() + 1;
    std::vector<std::size_t> distance(circuit.nets.size(), infinity);
    for (NetId net : circuit.primaryOutputs) distance[net] = 0;
    for (auto it = circuit.topologicalOrder.rbegin();
         it != circuit.topologicalOrder.rend(); ++it) {
        const Gate& gate = circuit.gates[*it];
        for (NetId input : gate.inputs)
            distance[input] = std::min(distance[input], distance[gate.output] + 1);
    }
    auto siteDistance = [&](const Fault& fault) {
        if (const auto* stem = std::get_if<NetStem>(&fault.site))
            return distance[stem->net];
        if (const auto* branch = std::get_if<GateInputBranch>(&fault.site))
            return distance[circuit.gates[branch->sink.gate].output];
        return std::size_t{0};
    };
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        return siteDistance(faults[a]) < siteDistance(faults[b]);
    });
    return order;
}
}

ATPGRunResult ATPGEngine::run(const Circuit& circuit, const ATPGRunConfig& config,
                              const std::vector<TestPattern>& seeds, bool faultsimOnly)
{
    const std::clock_t cpuStart = std::clock();
    const auto wallStart = std::chrono::steady_clock::now();
    ATPGRunResult result;
    result.uncollapsedFaults = FaultGenerator::generate(circuit);
    result.evaluatedFaults = config.collapseNone ? result.uncollapsedFaults :
        FaultCollapser::collapse(circuit, result.uncollapsedFaults, config.collapse).retainedFaults;
    result.status.assign(result.evaluatedFaults.size(), FaultStatus::Aborted);
    result.faultResults.resize(result.evaluatedFaults.size());
    const FaultSimulator simulator(config.simulation);
    std::minstd_rand random(config.seed);
    for (const TestPattern& seed : seeds) result.vectors.push_back(fill(seed, config.fill, random));
    auto table = simulator.simulate(circuit, result.evaluatedFaults, result.vectors);
    for (std::size_t index : table.detectedFaults) result.status[index] = FaultStatus::Detected;

    const ATPGConfig perFault{
        config.backtrackLimit, config.timeLimitSeconds,
        cpuStart + static_cast<std::clock_t>(config.timeLimitSeconds * CLOCKS_PER_SEC),
        wallStart + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(std::max(1.0, config.timeLimitSeconds * 3.0))),
        !config.faultDropping};
    DAlgorithmStrategy dAlgorithm;
    PODEMStrategy podem;
    FANStrategy fan;
    SATStrategy sat;
    const IATPGStrategy& strategy = config.algorithm == ATPGAlgorithm::PODEM ?
        static_cast<const IATPGStrategy&>(podem) :
        config.algorithm == ATPGAlgorithm::FAN ?
        static_cast<const IATPGStrategy&>(fan) :
        config.algorithm == ATPGAlgorithm::SAT ?
        static_cast<const IATPGStrategy&>(sat) :
        static_cast<const IATPGStrategy&>(dAlgorithm);
    const bool useSatFallback = config.satFallback && config.algorithm != ATPGAlgorithm::SAT;
    if (!faultsimOnly) {
        const FaultOrder selectedOrder = !config.faultDropping ? FaultOrder::Original :
            config.faultOrder == FaultOrder::Automatic ?
            (config.algorithm == ATPGAlgorithm::DAlgorithm ? FaultOrder::OutputFirst :
                FaultOrder::Original) : config.faultOrder;
        const auto order = faultOrder(circuit, result.evaluatedFaults, selectedOrder);
        for (std::size_t index : order) {
            if (result.status[index] == FaultStatus::Detected) continue;
            if (std::clock() >= perFault.cpuDeadline ||
                std::chrono::steady_clock::now() >= perFault.wallDeadline) {
                result.budgetExhausted = true;
                break;
            }
            FaultATPGResult found = strategy.generate(circuit, result.evaluatedFaults[index], perFault);
            // A structural abort is an undecided fault, not a classification.
            // The complete engine decides it, which is what turns an aborted
            // fault into either a pattern or a redundancy proof.
            if (found.status == FaultStatus::Aborted && useSatFallback &&
                found.reason != "total time limit") {
                FaultATPGResult decided =
                    sat.generate(circuit, result.evaluatedFaults[index], perFault);
                decided.decisions = found.decisions;
                decided.backtracks = found.backtracks;
                if (decided.status != FaultStatus::Aborted)
                    decided.reason = found.reason + ", then " + decided.reason;
                found = std::move(decided);
            }
            result.faultResults[index] = found;
            result.decisions += found.decisions;
            result.backtracks += found.backtracks;
            if (found.reason == "total time limit") result.budgetExhausted = true;
            if (found.status == FaultStatus::Detected) {
                const TestPattern binary = fill(found.cube, config.fill, random);
                if (config.faultDropping) {
                    std::vector<Fault> activeFaults;
                    std::vector<std::size_t> activeIndices;
                    activeFaults.reserve(result.evaluatedFaults.size());
                    activeIndices.reserve(result.evaluatedFaults.size());
                    for (std::size_t candidate = 0; candidate < result.status.size(); ++candidate) {
                        if (result.status[candidate] == FaultStatus::Detected) continue;
                        activeFaults.push_back(result.evaluatedFaults[candidate]);
                        activeIndices.push_back(candidate);
                    }
                    const auto newPattern = simulator.simulate(circuit, activeFaults, {binary});
                    bool verified = false;
                    for (std::size_t hit : newPattern.detectedFaults) {
                        const std::size_t original = activeIndices[hit];
                        verified |= original == index;
                        result.status[original] = FaultStatus::Detected;
                    }
                    if (!verified)
                        throw std::logic_error("ATPG cube failed independent fault simulation");
                } else {
                    const auto verification = simulator.simulate(circuit,
                        {result.evaluatedFaults[index]}, {binary});
                    if (verification.detectedFaults.empty())
                        throw std::logic_error("ATPG cube failed independent fault simulation");
                    result.status[index] = FaultStatus::Detected;
                }
                result.vectors.push_back(binary);
            } else {
                result.status[index] = found.status;
            }
        }
    }
    result.patternsBeforeCompaction = result.vectors.size();
    table = simulator.simulate(circuit, result.evaluatedFaults, result.vectors);
    // Which faults a vector detects does not depend on the other vectors, so
    // the compacted detection table is the retained rows of this one. A second
    // full fault simulation of the compacted set would only reproduce it.
    const auto kept = PatternCompactor::keptIndices(table);
    std::vector<TestPattern> compacted;
    std::vector<std::vector<std::size_t>> keptRows;
    compacted.reserve(kept.size());
    keptRows.reserve(kept.size());
    for (std::size_t index : kept) {
        compacted.push_back(result.vectors[index]);
        keptRows.push_back(table.detectedByPattern[index]);
    }
    result.vectors = std::move(compacted);
    result.simulation = detail::finishResult(std::move(keptRows), result.evaluatedFaults.size());
    if (result.simulation.detectedFaults != table.detectedFaults)
        throw std::logic_error("pattern compaction changed detected fault set");
    for (std::size_t hit : result.simulation.detectedFaults) result.status[hit] = FaultStatus::Detected;
    for (std::size_t index = 0; index < result.status.size(); ++index) {
        auto& search = result.faultResults[index];
        if (search.attempted) continue;
        search.status = result.status[index];
        search.reason = result.status[index] == FaultStatus::Detected ?
            "detected by seed pattern or fault dropping" : faultsimOnly ?
            "not evaluated by ATPG in fault simulation mode" :
            "not attempted before total run budget expired";
    }
    result.cpuSeconds = double(std::clock() - cpuStart) / CLOCKS_PER_SEC;
    result.wallSeconds = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - wallStart).count();
    return result;
}
} // namespace fatag
