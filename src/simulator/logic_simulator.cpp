#include "logic_simulator.hpp"

#include <stdexcept>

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

std::string LogicSimulator::evaluate(const Circuit& circuit, std::string_view inputs)
{
    std::vector<LogicValue> values;
    values.reserve(inputs.size());
    for (char digit : inputs) {
        values.push_back(parseValue(digit));
    }

    const auto outputs = evaluate(circuit, values);
    std::string result;
    result.reserve(outputs.size());
    for (LogicValue value : outputs) {
        result.push_back(formatValue(value));
    }
    return result;
}

std::vector<LogicValue> LogicSimulator::evaluate(const Circuit& circuit,
                                                const std::vector<LogicValue>& inputs)
{
    const auto nets = evaluateNets(circuit, inputs);
    std::vector<LogicValue> outputs;
    outputs.reserve(circuit.primaryOutputs.size());
    for (NetId output : circuit.primaryOutputs) {
        outputs.push_back(nets[output]);
    }
    return outputs;
}

std::vector<LogicValue> LogicSimulator::evaluateNets(const Circuit& circuit,
                                                    const std::vector<LogicValue>& inputs)
{
    if (inputs.size() != circuit.primaryInputs.size()) {
        throw std::invalid_argument("expected " + std::to_string(circuit.primaryInputs.size()) +
                                    " input values, got " + std::to_string(inputs.size()));
    }

    std::vector<LogicValue> nets(circuit.nets.size(), LogicValue::X);
    for (std::size_t index = 0; index < inputs.size(); ++index) {
        nets[circuit.primaryInputs[index]] = inputs[index];
    }

    for (GateId id : circuit.topologicalOrder) {
        const Gate& gate = circuit.gates[id];
        nets[gate.output] = evaluateGate(gate, nets);
    }
    return nets;
}

} // namespace fatag
