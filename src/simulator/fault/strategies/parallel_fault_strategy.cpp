#include "parallel_fault_strategy.hpp"

#include "simulator/fault/simulation_core.hpp"

#include <algorithm>

namespace fatag {
namespace {

struct FaultBatch {
    std::size_t first;
    std::size_t count;
    std::uint64_t active;
    std::vector<detail::InjectionMask> stems;
    std::vector<std::vector<detail::InjectionMask>> branches;
    std::vector<detail::InjectionMask> outputTaps;
};

std::vector<FaultBatch> makeBatches(const Circuit& circuit,
                                    const std::vector<detail::FaultLocation>& faults)
{
    std::vector<FaultBatch> batches;
    batches.reserve((faults.size() + 62) / 63);
    for (std::size_t first = 0; first < faults.size(); first += 63) {
        FaultBatch batch;
        batch.first = first;
        batch.count = std::min<std::size_t>(63, faults.size() - first);
        batch.active = detail::activeMask(batch.count + 1); // Bit 0 is fault-free.
        batch.stems.resize(circuit.nets.size());
        batch.outputTaps.resize(circuit.nets.size());
        batch.branches.reserve(circuit.gates.size());
        for (const Gate& gate : circuit.gates) {
            batch.branches.emplace_back(gate.inputs.size());
        }
        for (std::size_t local = 0; local < batch.count; ++local) {
            const auto& fault = faults[first + local];
            const std::uint64_t lane = std::uint64_t{1} << (local + 1);
            detail::InjectionMask* mask = nullptr;
            switch (fault.kind) {
            case detail::SiteKind::Stem: mask = &batch.stems[fault.net]; break;
            case detail::SiteKind::GateInput:
                mask = &batch.branches[fault.gate][fault.pin]; break;
            case detail::SiteKind::OutputTap: mask = &batch.outputTaps[fault.net]; break;
            }
            if (fault.stuck == StuckAt::Zero) mask->sa0 |= lane;
            else mask->sa1 |= lane;
        }
        batches.push_back(std::move(batch));
    }
    return batches;
}

} // namespace

SimulationResult ParallelFaultStrategy::simulate(const Circuit& circuit,
                                                  const std::vector<Fault>& faults,
                                                  const std::vector<TestPattern>& patterns) const
{
    const auto parsed = detail::parsePatterns(circuit, patterns);
    const auto locations = detail::validateFaults(circuit, faults);
    const auto batches = makeBatches(circuit, locations);
    std::vector<std::vector<std::size_t>> detections(patterns.size());

    for (std::size_t pattern = 0; pattern < parsed.size(); ++pattern) {
        for (const FaultBatch& batch : batches) {
            std::vector<detail::PackedValue> nets(circuit.nets.size());
            for (std::size_t input = 0; input < circuit.primaryInputs.size(); ++input) {
                const NetId net = circuit.primaryInputs[input];
                detail::PackedValue value;
                if (parsed[pattern][input] != LogicValue::X) {
                    value.known = batch.active;
                    if (parsed[pattern][input] == LogicValue::One) value.ones = batch.active;
                }
                nets[net] = detail::inject(value, batch.stems[net], batch.active);
            }
            for (GateId id : circuit.topologicalOrder) {
                const Gate& gate = circuit.gates[id];
                auto value = detail::packedGate(gate.type, gate.inputs.size(), batch.active,
                    [&](std::size_t pin) {
                        return detail::inject(nets[gate.inputs[pin]],
                                              batch.branches[id][pin], batch.active);
                    });
                nets[gate.output] = detail::inject(value, batch.stems[gate.output], batch.active);
            }

            std::uint64_t detected = 0;
            for (NetId output : circuit.primaryOutputs) {
                const auto value = detail::inject(nets[output], batch.outputTaps[output],
                                                  batch.active);
                if ((value.known & 1U) == 0) continue;
                const std::uint64_t faultyLanes = batch.active & ~std::uint64_t{1};
                detected |= (value.ones & 1U ? ~value.ones : value.ones) &
                            value.known & faultyLanes;
            }
            for (std::size_t local = 0; local < batch.count; ++local) {
                if (detected & (std::uint64_t{1} << (local + 1))) {
                    detections[pattern].push_back(batch.first + local);
                }
            }
        }
    }
    return detail::finishResult(std::move(detections), faults.size());
}

} // namespace fatag
