#include "parallel_pattern_strategy.hpp"

#include "simulator/fault/simulation_core.hpp"

#include <algorithm>

namespace fatag {
namespace {

detail::PackedValue packInput(const std::vector<std::vector<LogicValue>>& patterns,
                              std::size_t start, std::size_t count, std::size_t input)
{
    detail::PackedValue packed;
    for (std::size_t lane = 0; lane < count; ++lane) {
        const LogicValue value = patterns[start + lane][input];
        if (value != LogicValue::X) {
            packed.known |= std::uint64_t{1} << lane;
            if (value == LogicValue::One) packed.ones |= std::uint64_t{1} << lane;
        }
    }
    return packed;
}

detail::InjectionMask fullFaultMask(const detail::FaultLocation& fault,
                                    std::uint64_t active)
{
    return fault.stuck == StuckAt::Zero ? detail::InjectionMask{active, 0}
                                        : detail::InjectionMask{0, active};
}

} // namespace

SimulationResult ParallelPatternStrategy::simulate(const Circuit& circuit,
                                                    const std::vector<Fault>& faults,
                                                    const std::vector<TestPattern>& patterns) const
{
    const auto parsed = detail::parsePatterns(circuit, patterns);
    const auto locations = detail::validateFaults(circuit, faults);
    std::vector<std::vector<std::size_t>> detections(patterns.size());

    for (std::size_t start = 0; start < patterns.size(); start += 64) {
        const std::size_t count = std::min<std::size_t>(64, patterns.size() - start);
        const std::uint64_t active = detail::activeMask(count);
        std::vector<detail::PackedValue> good(circuit.nets.size());
        for (std::size_t input = 0; input < circuit.primaryInputs.size(); ++input) {
            good[circuit.primaryInputs[input]] = packInput(parsed, start, count, input);
        }
        for (GateId id : circuit.topologicalOrder) {
            const Gate& gate = circuit.gates[id];
            good[gate.output] = detail::packedGate(gate.type, gate.inputs.size(), active,
                [&](std::size_t pin) { return good[gate.inputs[pin]]; });
        }

        for (std::size_t faultIndex = 0; faultIndex < locations.size(); ++faultIndex) {
            const detail::FaultLocation& fault = locations[faultIndex];
            const auto mask = fullFaultMask(fault, active);
            auto faulty = good;
            if (fault.kind == detail::SiteKind::Stem && !circuit.nets[fault.net].driver) {
                faulty[fault.net] = detail::inject(faulty[fault.net], mask, active);
            }
            for (GateId id : circuit.topologicalOrder) {
                const Gate& gate = circuit.gates[id];
                auto value = detail::packedGate(gate.type, gate.inputs.size(), active,
                    [&](std::size_t pin) {
                        auto input = faulty[gate.inputs[pin]];
                        if (fault.kind == detail::SiteKind::GateInput && fault.gate == id &&
                            fault.pin == pin) {
                            input = detail::inject(input, mask, active);
                        }
                        return input;
                    });
                if (fault.kind == detail::SiteKind::Stem && fault.net == gate.output) {
                    value = detail::inject(value, mask, active);
                }
                faulty[gate.output] = value;
            }

            std::uint64_t detected = 0;
            for (NetId output : circuit.primaryOutputs) {
                auto value = faulty[output];
                if (fault.kind == detail::SiteKind::OutputTap && fault.net == output) {
                    value = detail::inject(value, mask, active);
                }
                detected |= detail::differences(good[output], value, active);
            }
            for (std::size_t lane = 0; lane < count; ++lane) {
                if (detected & (std::uint64_t{1} << lane)) {
                    detections[start + lane].push_back(faultIndex);
                }
            }
        }
    }
    return detail::finishResult(std::move(detections), faults.size());
}

} // namespace fatag
