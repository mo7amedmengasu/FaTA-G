#include "simulation_core.hpp"

#include <algorithm>
#include <stdexcept>

namespace fatag::detail {

std::vector<std::vector<LogicValue>> parsePatterns(const Circuit& circuit,
                                                   const std::vector<TestPattern>& patterns)
{
    std::vector<std::vector<LogicValue>> parsed;
    parsed.reserve(patterns.size());
    for (std::size_t index = 0; index < patterns.size(); ++index) {
        const std::string& bits = patterns[index].bits;
        if (bits.size() != circuit.primaryInputs.size()) {
            throw std::invalid_argument("pattern " + std::to_string(index) + " has " +
                std::to_string(bits.size()) + " bits; expected " +
                std::to_string(circuit.primaryInputs.size()));
        }
        auto& values = parsed.emplace_back();
        values.reserve(bits.size());
        for (char bit : bits) {
            switch (bit) {
            case '0': values.push_back(LogicValue::Zero); break;
            case '1': values.push_back(LogicValue::One); break;
            case 'x':
            case 'X': values.push_back(LogicValue::X); break;
            default:
                throw std::invalid_argument("pattern " + std::to_string(index) +
                                            " contains a character other than 0, 1, or X");
            }
        }
    }
    return parsed;
}

std::vector<FaultLocation> validateFaults(const Circuit& circuit,
                                          const std::vector<Fault>& faults)
{
    std::vector<FaultLocation> locations;
    locations.reserve(faults.size());
    for (const Fault& fault : faults) {
        if (const auto* stem = std::get_if<NetStem>(&fault.site)) {
            if (stem->net >= circuit.nets.size()) {
                throw std::invalid_argument("fault stem net is out of range");
            }
            locations.push_back({SiteKind::Stem, stem->net, 0, 0, fault.value});
        } else if (const auto* branch = std::get_if<GateInputBranch>(&fault.site)) {
            if (branch->net >= circuit.nets.size() ||
                branch->sink.gate >= circuit.gates.size() ||
                branch->sink.pin >= circuit.gates[branch->sink.gate].inputs.size() ||
                circuit.gates[branch->sink.gate].inputs[branch->sink.pin] != branch->net) {
                throw std::invalid_argument("fault branch does not match a circuit input pin");
            }
            locations.push_back({SiteKind::GateInput, branch->net, branch->sink.gate,
                                 branch->sink.pin, fault.value});
        } else {
            const NetId net = std::get<PrimaryOutputBranch>(fault.site).net;
            if (net >= circuit.nets.size() || !circuit.nets[net].isPrimaryOutput) {
                throw std::invalid_argument("fault output tap is not a primary output");
            }
            locations.push_back({SiteKind::OutputTap, net, 0, 0, fault.value});
        }
    }
    return locations;
}

SimulationResult finishResult(std::vector<std::vector<std::size_t>> detectedByPattern,
                              std::size_t faultCount)
{
    SimulationResult result;
    result.totalFaults = faultCount;
    result.detectedByPattern = std::move(detectedByPattern);
    std::vector<bool> detected(faultCount);
    for (auto& row : result.detectedByPattern) {
        std::sort(row.begin(), row.end());
        row.erase(std::unique(row.begin(), row.end()), row.end());
        for (std::size_t index : row) {
            detected[index] = true;
        }
    }
    for (std::size_t index = 0; index < faultCount; ++index) {
        (detected[index] ? result.detectedFaults : result.undetectedFaults).push_back(index);
    }
    if (faultCount != 0) {
        result.faultCoveragePercent = 100.0 * static_cast<double>(result.detectedFaults.size()) /
                                      static_cast<double>(faultCount);
    }
    return result;
}

LogicValue scalarGate(GateType type, const std::vector<LogicValue>& inputs)
{
    switch (type) {
    case GateType::AND:
    case GateType::NAND: {
        bool unknown = false;
        for (LogicValue value : inputs) {
            if (value == LogicValue::Zero) {
                return type == GateType::AND ? LogicValue::Zero : LogicValue::One;
            }
            unknown |= value == LogicValue::X;
        }
        if (unknown) return LogicValue::X;
        return type == GateType::AND ? LogicValue::One : LogicValue::Zero;
    }
    case GateType::OR:
    case GateType::NOR: {
        bool unknown = false;
        for (LogicValue value : inputs) {
            if (value == LogicValue::One) {
                return type == GateType::OR ? LogicValue::One : LogicValue::Zero;
            }
            unknown |= value == LogicValue::X;
        }
        if (unknown) return LogicValue::X;
        return type == GateType::OR ? LogicValue::Zero : LogicValue::One;
    }
    case GateType::XOR:
    case GateType::XNOR: {
        bool parity = false;
        for (LogicValue value : inputs) {
            if (value == LogicValue::X) return LogicValue::X;
            parity ^= value == LogicValue::One;
        }
        if (type == GateType::XNOR) parity = !parity;
        return parity ? LogicValue::One : LogicValue::Zero;
    }
    case GateType::NOT:
        if (inputs[0] == LogicValue::X) return LogicValue::X;
        return inputs[0] == LogicValue::Zero ? LogicValue::One : LogicValue::Zero;
    case GateType::BUFF:
        return inputs[0];
    }
    throw std::logic_error("unsupported gate type");
}

} // namespace fatag::detail
