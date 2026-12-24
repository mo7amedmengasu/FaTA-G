#include "implication.hpp"

#include <stdexcept>

namespace fatag {
namespace {
Ternary forced(StuckAt value)
{
    return value == StuckAt::Zero ? Ternary::Zero : Ternary::One;
}
void inject(LogicPair& value, const Fault& fault, NetId net, GateId gate,
            std::size_t pin, int site)
{
    if (site == 0) {
        if (const auto* stem = std::get_if<NetStem>(&fault.site)) {
            if (stem->net == net) value.faulty = forced(fault.value);
        }
    } else if (site == 1) {
        if (const auto* branch = std::get_if<GateInputBranch>(&fault.site)) {
            if (branch->net == net && branch->sink.gate == gate && branch->sink.pin == pin)
                value.faulty = forced(fault.value);
        }
    } else {
        if (const auto* tap = std::get_if<PrimaryOutputBranch>(&fault.site)) {
            if (tap->net == net) value.faulty = forced(fault.value);
        }
    }
}
bool differs(LogicPair value)
{
    return value.good != Ternary::X && value.faulty != Ternary::X &&
           value.good != value.faulty;
}
} // namespace

ImplicationState imply(const Circuit& circuit, const Fault& fault, const std::string& piCube)
{
    if (piCube.size() != circuit.primaryInputs.size())
        throw std::invalid_argument("PI cube has incorrect width");
    ImplicationState state;
    state.nets.resize(circuit.nets.size());
    for (std::size_t i = 0; i < piCube.size(); ++i) {
        Ternary value = piCube[i] == '0' ? Ternary::Zero :
                        piCube[i] == '1' ? Ternary::One : Ternary::X;
        auto& net = state.nets[circuit.primaryInputs[i]];
        net = {value, value};
        inject(net, fault, circuit.primaryInputs[i], 0, 0, 0);
    }
    for (GateId id : circuit.topologicalOrder) {
        const Gate& gate = circuit.gates[id];
        std::vector<LogicPair> inputs;
        bool dInput = false;
        for (std::size_t pin = 0; pin < gate.inputs.size(); ++pin) {
            auto value = state.nets[gate.inputs[pin]];
            inject(value, fault, gate.inputs[pin], id, pin, 1);
            dInput |= differs(value);
            inputs.push_back(value);
        }
        auto value = evaluateGate(gate.type, inputs);
        inject(value, fault, gate.output, 0, 0, 0);
        state.nets[gate.output] = value;
        if (dInput && (value.good == Ternary::X || value.faulty == Ternary::X))
            state.dFrontier.push_back(id);
    }
    for (NetId net : circuit.primaryOutputs) {
        auto value = state.nets[net];
        inject(value, fault, net, 0, 0, 2);
        state.detected |= differs(value);
        state.potential |= value.good == Ternary::X || value.faulty == Ternary::X;
    }
    return state;
}

} // namespace fatag
