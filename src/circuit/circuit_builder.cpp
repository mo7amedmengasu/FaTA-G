#include "circuit_builder.hpp"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace fatag {

namespace {

using NetIds = std::unordered_map<std::string_view, NetId>;

[[noreturn]] void fail(ErrorCode code, SourceLocation location, std::string_view message)
{
    throw ParseError(code, location.line, location.column, message);
}

NetId registerNet(Circuit& circuit, NetIds& ids, const NetName& net, std::optional<GateId> driver)
{
    const NetId id = circuit.nets.size();
    const auto [existing, inserted] = ids.emplace(net.name, id);
    if (!inserted) {
        if (!driver && !circuit.nets[existing->second].driver) {
            fail(ErrorCode::DuplicateDeclaration, net.location,
                 "duplicate INPUT declaration for '" + net.name + "'");
        }
        fail(ErrorCode::DuplicateDriver, net.location, "duplicate driver for net '" + net.name + "'");
    }
    circuit.nets.push_back({net.name, driver, {}});
    return id;
}

NetId resolveNet(const NetIds& ids, const NetName& net, ErrorCode code, std::string_view description)
{
    const auto entry = ids.find(net.name);
    if (entry == ids.end()) {
        fail(code, net.location, std::string(description) + " '" + net.name + "'");
    }
    return entry->second;
}

void connectPins(Circuit& circuit, const NetIds& ids,
                 const std::vector<const GateDeclaration*>& declarations)
{
    for (GateId id = 0; id < circuit.gates.size(); ++id) {
        Gate& gate = circuit.gates[id];
        const auto& inputs = declarations[id]->inputs;
        gate.inputs.reserve(inputs.size());
        for (const NetName& name : inputs) {
            const NetId input = resolveNet(ids, name, ErrorCode::UndrivenNet, "undriven input net");
            circuit.nets[input].fanout.push_back({id, gate.inputs.size()});
            gate.inputs.push_back(input);
        }
    }
}

[[noreturn]] void reportCycle(const Circuit& circuit, const std::vector<std::size_t>& remaining)
{
    const auto first = std::find_if(remaining.begin(), remaining.end(),
                                    [](std::size_t count) { return count != 0; });
    GateId id = static_cast<GateId>(first - remaining.begin());
    std::vector<bool> visited(circuit.gates.size());

    // Follow unprocessed predecessors until a gate repeats so the error points into the cycle.
    while (!visited[id]) {
        visited[id] = true;
        for (NetId input : circuit.gates[id].inputs) {
            const auto driver = circuit.nets[input].driver;
            if (driver && remaining[*driver] != 0) {
                id = *driver;
                break;
            }
        }
    }

    const Gate& gate = circuit.gates[id];
    fail(ErrorCode::CombinationalLoop, {gate.line, gate.column},
         "combinational loop through net '" + circuit.nets[gate.output].name + "'");
}

void levelize(Circuit& circuit)
{
    std::vector<std::size_t> remaining(circuit.gates.size());
    auto& order = circuit.topologicalOrder;
    order.reserve(circuit.gates.size());

    for (GateId id = 0; id < circuit.gates.size(); ++id) {
        for (NetId input : circuit.gates[id].inputs) {
            if (circuit.nets[input].driver) {
                ++remaining[id];
            }
        }
        if (remaining[id] == 0) {
            order.push_back(id);
        }
    }

    // The topological order also serves as the queue of ready gates.
    for (std::size_t index = 0; index < order.size(); ++index) {
        const Gate& gate = circuit.gates[order[index]];
        Net& output = circuit.nets[gate.output];
        for (NetId input : gate.inputs) {
            output.level = std::max(output.level, circuit.nets[input].level + 1);
        }
        circuit.depth = std::max(circuit.depth, output.level);

        for (const InputPin& sink : output.fanout) {
            if (--remaining[sink.gate] == 0) {
                order.push_back(sink.gate);
            }
        }
    }

    if (order.size() != circuit.gates.size()) {
        reportCycle(circuit, remaining);
    }
}

} // namespace

Circuit CircuitBuilder::build(const ParsedNetlist& netlist)
{
    Circuit circuit;
    NetIds ids;
    std::unordered_set<std::string_view> outputNames;
    std::vector<const NetName*> outputs;
    std::vector<const GateDeclaration*> gates;

    // Register drivers in source order and retain references until all names are known.
    for (const Declaration& declaration : netlist.declarations) {
        if (const auto* input = std::get_if<PrimaryInputDeclaration>(&declaration)) {
            circuit.primaryInputs.push_back(registerNet(circuit, ids, input->net, std::nullopt));
        } else if (const auto* output = std::get_if<PrimaryOutputDeclaration>(&declaration)) {
            const NetName& net = output->net;
            if (!outputNames.insert(net.name).second) {
                fail(ErrorCode::DuplicateDeclaration, net.location,
                     "duplicate OUTPUT declaration for '" + net.name + "'");
            }
            outputs.push_back(&net);
        } else {
            const auto& gate = std::get<GateDeclaration>(declaration);
            const NetId net = registerNet(circuit, ids, gate.output, circuit.gates.size());
            circuit.gates.push_back({gate.type, net, {}, gate.output.location.line,
                                     gate.output.location.column});
            gates.push_back(&gate);
        }
    }

    if (circuit.primaryInputs.empty() || outputs.empty()) {
        fail(ErrorCode::MissingDeclaration, netlist.endOfFile,
             "netlist requires at least one INPUT and one OUTPUT");
    }

    connectPins(circuit, ids, gates);
    for (const NetName* name : outputs) {
        const NetId output = resolveNet(ids, *name, ErrorCode::MissingOutputNet, "unknown OUTPUT net");
        circuit.nets[output].isPrimaryOutput = true;
        circuit.primaryOutputs.push_back(output);
    }
    levelize(circuit);
    return circuit;
}

} // namespace fatag
