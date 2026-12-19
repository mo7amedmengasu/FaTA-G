#include "circuit_builder.hpp"

#include <stdexcept>
#include <utility>

namespace fatag {

LogicCircuit buildCircuit(Circuit parsed)
{
    if (parsed.topologicalOrder.size() != parsed.gates.size()) {
        throw std::invalid_argument("circuit is missing its topological gate order");
    }

    // Verify the parser's order before evaluation indexes the graph by ID.
    std::vector<bool> available(parsed.nets.size());
    for (NetId input : parsed.primaryInputs) {
        if (input >= available.size() || available[input]) {
            throw std::invalid_argument("invalid primary input in circuit graph");
        }
        available[input] = true;
    }

    for (GateId id : parsed.topologicalOrder) {
        if (id >= parsed.gates.size()) {
            throw std::invalid_argument("invalid gate ID in topological order");
        }
        const Gate& gate = parsed.gates[id];
        if (gate.output >= available.size() || available[gate.output] || gate.inputs.empty()) {
            throw std::invalid_argument("invalid gate connections in circuit graph");
        }
        for (NetId input : gate.inputs) {
            if (input >= available.size() || !available[input]) {
                throw std::invalid_argument("topological order places a gate before its input");
            }
        }
        available[gate.output] = true;
    }

    for (NetId output : parsed.primaryOutputs) {
        if (output >= available.size() || !available[output]) {
            throw std::invalid_argument("invalid primary output in circuit graph");
        }
    }
    return LogicCircuit(std::move(parsed));
}

} // namespace fatag
