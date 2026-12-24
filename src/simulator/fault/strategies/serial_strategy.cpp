#include "serial_strategy.hpp"

#include "simulator/fault/simulation_core.hpp"

namespace fatag {
namespace {

LogicValue forcedValue(StuckAt stuck)
{
    return stuck == StuckAt::Zero ? LogicValue::Zero : LogicValue::One;
}

std::vector<LogicValue> evaluateFaulty(const Circuit& circuit,
                                       const std::vector<LogicValue>& pattern,
                                       const detail::FaultLocation& fault)
{
    std::vector<LogicValue> nets(circuit.nets.size(), LogicValue::X);
    for (std::size_t index = 0; index < pattern.size(); ++index) {
        const NetId net = circuit.primaryInputs[index];
        nets[net] = fault.kind == detail::SiteKind::Stem && fault.net == net
                        ? forcedValue(fault.stuck) : pattern[index];
    }

    for (GateId id : circuit.topologicalOrder) {
        const Gate& gate = circuit.gates[id];
        std::vector<LogicValue> inputs;
        inputs.reserve(gate.inputs.size());
        for (std::size_t pin = 0; pin < gate.inputs.size(); ++pin) {
            const LogicValue value = fault.kind == detail::SiteKind::GateInput &&
                                     fault.gate == id && fault.pin == pin
                                         ? forcedValue(fault.stuck) : nets[gate.inputs[pin]];
            inputs.push_back(value);
        }
        nets[gate.output] = fault.kind == detail::SiteKind::Stem && fault.net == gate.output
                                ? forcedValue(fault.stuck) : detail::scalarGate(gate.type, inputs);
    }

    std::vector<LogicValue> outputs;
    outputs.reserve(circuit.primaryOutputs.size());
    for (NetId net : circuit.primaryOutputs) {
        outputs.push_back(fault.kind == detail::SiteKind::OutputTap && fault.net == net
                              ? forcedValue(fault.stuck) : nets[net]);
    }
    return outputs;
}

} // namespace

SimulationResult SerialStrategy::simulate(const Circuit& circuit,
                                          const std::vector<Fault>& faults,
                                          const std::vector<TestPattern>& patterns) const
{
    const auto parsed = detail::parsePatterns(circuit, patterns);
    const auto locations = detail::validateFaults(circuit, faults);
    std::vector<std::vector<std::size_t>> detections(patterns.size());
    for (std::size_t pattern = 0; pattern < parsed.size(); ++pattern) {
        const auto goodNets = LogicSimulator::evaluateNets(circuit, parsed[pattern]);
        for (std::size_t fault = 0; fault < locations.size(); ++fault) {
            const auto faultyOutputs = evaluateFaulty(circuit, parsed[pattern], locations[fault]);
            for (std::size_t output = 0; output < circuit.primaryOutputs.size(); ++output) {
                const LogicValue good = goodNets[circuit.primaryOutputs[output]];
                const LogicValue bad = faultyOutputs[output];
                if (good != LogicValue::X && bad != LogicValue::X && good != bad) {
                    detections[pattern].push_back(fault);
                    break;
                }
            }
        }
    }
    return detail::finishResult(std::move(detections), faults.size());
}

} // namespace fatag
