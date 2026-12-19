#include "circuit.hpp"

#include <stdexcept>
#include <utility>

namespace fatag {
namespace {

LogicValue invert(LogicValue value)
{
    switch (value) {
    case LogicValue::Zero: return LogicValue::One;
    case LogicValue::One: return LogicValue::Zero;
    case LogicValue::X: return LogicValue::X;
    }
    throw std::logic_error("invalid logic value");
}

LogicValue evaluateAndOr(const Gate& gate, const std::vector<LogicValue>& nets,
                         LogicValue controllingValue)
{
    bool hasUnknown = false;
    for (NetId input : gate.inputs) {
        const LogicValue value = nets[input];
        if (value == controllingValue) {
            return controllingValue;
        }
        if (value == LogicValue::X) {
            hasUnknown = true;
        }
    }
    return hasUnknown ? LogicValue::X : invert(controllingValue);
}

LogicValue evaluateXor(const Gate& gate, const std::vector<LogicValue>& nets)
{
    LogicValue parity = LogicValue::Zero;
    for (NetId input : gate.inputs) {
        const LogicValue value = nets[input];
        if (value == LogicValue::X) {
            return LogicValue::X;
        }
        if (value == LogicValue::One) {
            parity = invert(parity);
        }
    }
    return parity;
}

LogicValue evaluateGate(const Gate& gate, const std::vector<LogicValue>& nets)
{
    switch (gate.type) {
    case GateType::AND: return evaluateAndOr(gate, nets, LogicValue::Zero);
    case GateType::OR: return evaluateAndOr(gate, nets, LogicValue::One);
    case GateType::NOT: return invert(nets[gate.inputs.front()]);
    case GateType::NAND: return invert(evaluateAndOr(gate, nets, LogicValue::Zero));
    case GateType::NOR: return invert(evaluateAndOr(gate, nets, LogicValue::One));
    case GateType::XOR: return evaluateXor(gate, nets);
    case GateType::XNOR: return invert(evaluateXor(gate, nets));
    case GateType::BUFF: return nets[gate.inputs.front()];
    }
    throw std::logic_error("unsupported gate type");
}

LogicValue parseValue(char digit)
{
    switch (digit) {
    case '0': return LogicValue::Zero;
    case '1': return LogicValue::One;
    case 'x':
    case 'X': return LogicValue::X;
    default: throw std::invalid_argument("input vector may contain only 0, 1, and X");
    }
}

char formatValue(LogicValue value)
{
    switch (value) {
    case LogicValue::Zero: return '0';
    case LogicValue::One: return '1';
    case LogicValue::X: return 'X';
    }
    throw std::logic_error("invalid logic value");
}

} // namespace

LogicCircuit::LogicCircuit(Circuit graph) : graph_(std::move(graph))
{
}

const Circuit& LogicCircuit::graph() const noexcept
{
    return graph_;
}

std::string LogicCircuit::evaluate(std::string_view inputs) const
{
    std::vector<LogicValue> values;
    values.reserve(inputs.size());
    for (char digit : inputs) {
        values.push_back(parseValue(digit));
    }

    const auto outputs = evaluate(values);
    std::string result;
    result.reserve(outputs.size());
    for (LogicValue value : outputs) {
        result.push_back(formatValue(value));
    }
    return result;
}

std::vector<LogicValue> LogicCircuit::evaluate(const std::vector<LogicValue>& inputs) const
{
    const auto nets = evaluateNets(inputs);
    std::vector<LogicValue> outputs;
    outputs.reserve(graph_.primaryOutputs.size());
    for (NetId output : graph_.primaryOutputs) {
        outputs.push_back(nets[output]);
    }
    return outputs;
}

std::vector<LogicValue> LogicCircuit::evaluateNets(const std::vector<LogicValue>& inputs) const
{
    if (inputs.size() != graph_.primaryInputs.size()) {
        throw std::invalid_argument("expected " + std::to_string(graph_.primaryInputs.size()) +
                                    " input values, got " + std::to_string(inputs.size()));
    }

    std::vector<LogicValue> nets(graph_.nets.size(), LogicValue::X);
    for (std::size_t index = 0; index < inputs.size(); ++index) {
        nets[graph_.primaryInputs[index]] = inputs[index];
    }

    for (GateId id : graph_.topologicalOrder) {
        const Gate& gate = graph_.gates[id];
        nets[gate.output] = evaluateGate(gate, nets);
    }
    return nets;
}

} // namespace fatag
