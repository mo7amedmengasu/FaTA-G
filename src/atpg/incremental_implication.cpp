#include "incremental_implication.hpp"

#include <algorithm>

namespace fatag::detail {

NetId siteNet(const Fault& fault)
{
    if (const auto* stem = std::get_if<NetStem>(&fault.site)) return stem->net;
    if (const auto* branch = std::get_if<GateInputBranch>(&fault.site)) return branch->net;
    return std::get<PrimaryOutputBranch>(fault.site).net;
}

bool effect(LogicPair value)
{
    return value.good != Ternary::X && value.faulty != Ternary::X &&
           value.good != value.faulty;
}

std::vector<NetId> oddInputs(const Gate& gate)
{
    std::vector<NetId> odd;
    for (NetId input : gate.inputs) {
        const auto found = std::find(odd.begin(), odd.end(), input);
        if (found == odd.end()) odd.push_back(input);
        else odd.erase(found);
    }
    return odd;
}

void Controllability::compute(const Circuit& circuit)
{
    const std::size_t n = circuit.nets.size();
    infinity = n + circuit.gates.size() + 1;
    zero.assign(n, 1);
    one.assign(n, 1);
    distanceToOutput.assign(n, infinity);
    for (NetId output : circuit.primaryOutputs) distanceToOutput[output] = 0;

    for (GateId id : circuit.topologicalOrder) {
        const Gate& gate = circuit.gates[id];
        std::size_t costZero = 1, costOne = 1;
        if (gate.type == GateType::NOT) {
            costZero += one[gate.inputs[0]]; costOne += zero[gate.inputs[0]];
        } else if (gate.type == GateType::BUFF) {
            costZero += zero[gate.inputs[0]]; costOne += one[gate.inputs[0]];
        } else if (gate.type == GateType::AND || gate.type == GateType::NAND) {
            std::size_t cheapestZero = infinity, allOne = 0;
            for (NetId input : gate.inputs) {
                cheapestZero = std::min(cheapestZero, zero[input]);
                allOne += one[input];
            }
            costZero += gate.type == GateType::AND ? cheapestZero : allOne;
            costOne += gate.type == GateType::AND ? allOne : cheapestZero;
        } else if (gate.type == GateType::OR || gate.type == GateType::NOR) {
            std::size_t allZero = 0, cheapestOne = infinity;
            for (NetId input : gate.inputs) {
                allZero += zero[input];
                cheapestOne = std::min(cheapestOne, one[input]);
            }
            costZero += gate.type == GateType::OR ? allZero : cheapestOne;
            costOne += gate.type == GateType::OR ? cheapestOne : allZero;
        } else {
            std::size_t even = 0, odd = infinity;
            for (NetId input : oddInputs(gate)) {
                const std::size_t nextEven = std::min(even + zero[input], odd + one[input]);
                const std::size_t nextOdd = std::min(even + one[input], odd + zero[input]);
                even = nextEven; odd = nextOdd;
            }
            costZero += gate.type == GateType::XOR ? even : odd;
            costOne += gate.type == GateType::XOR ? odd : even;
        }
        zero[gate.output] = std::min(costZero, infinity);
        one[gate.output] = std::min(costOne, infinity);
    }

    for (auto it = circuit.topologicalOrder.rbegin();
         it != circuit.topologicalOrder.rend(); ++it) {
        const Gate& gate = circuit.gates[*it];
        for (NetId input : gate.inputs)
            distanceToOutput[input] =
                std::min(distanceToOutput[input], distanceToOutput[gate.output] + 1);
    }
}

IncrementalImplication::IncrementalImplication(const Circuit& circuit, const Fault& fault)
    : circuit_(circuit),
      stem_(std::get_if<NetStem>(&fault.site)),
      branch_(std::get_if<GateInputBranch>(&fault.site)),
      tap_(std::get_if<PrimaryOutputBranch>(&fault.site)),
      stuck_(fault.value == StuckAt::Zero ? Ternary::Zero : Ternary::One),
      site_(siteNet(fault))
{
}

void IncrementalImplication::prepare()
{
    values_.assign(circuit_.nets.size(), {});
    position_.resize(circuit_.gates.size());
    queued_.assign(circuit_.gates.size(), false);
    for (std::size_t i = 0; i < circuit_.topologicalOrder.size(); ++i)
        position_[circuit_.topologicalOrder[i]] = i;
    for (NetId pi : circuit_.primaryInputs)
        if (stem_ && stem_->net == pi) values_[pi].faulty = stuck_;
    for (GateId id : circuit_.topologicalOrder)
        values_[circuit_.gates[id].output] = evaluate(id);

    std::vector<bool> reachable(circuit_.gates.size());
    std::vector<bool> seen(circuit_.nets.size());
    std::vector<NetId> pending;
    if (branch_) {
        reachable[branch_->sink.gate] = true;
        pending.push_back(circuit_.gates[branch_->sink.gate].output);
    } else {
        pending.push_back(site_);
    }
    for (std::size_t i = 0; i < pending.size(); ++i) {
        const NetId net = pending[i];
        if (seen[net]) continue;
        seen[net] = true;
        for (const InputPin& pin : circuit_.nets[net].fanout) {
            reachable[pin.gate] = true;
            pending.push_back(circuit_.gates[pin.gate].output);
        }
    }
    for (GateId id : circuit_.topologicalOrder)
        if (reachable[id]) reachableGates_.push_back(id);
}

void IncrementalImplication::assignPI(NetId net, Ternary bit)
{
    LogicPair value{bit, bit};
    if (stem_ && stem_->net == net) value.faulty = stuck_;
    if (value == values_[net]) return;
    trail_.push_back({net, values_[net]});
    values_[net] = value;
    schedule(net);
    while (!events_.empty()) {
        const GateId id = events_.top().second;
        events_.pop();
        queued_[id] = false;
        const NetId output = circuit_.gates[id].output;
        value = evaluate(id);
        if (value == values_[output]) continue;
        trail_.push_back({output, values_[output]});
        values_[output] = value;
        schedule(output);
    }
}

void IncrementalImplication::restore(std::size_t checkpoint)
{
    while (trail_.size() > checkpoint) {
        const auto entry = trail_.back();
        values_[entry.first] = entry.second;
        trail_.pop_back();
    }
}

void IncrementalImplication::snapshot(Snapshot& out) const
{
    out.nets = &values_;
    out.detected = false;
    out.potential = false;
    out.dFrontier.clear();
    for (NetId net : circuit_.primaryOutputs) {
        LogicPair value = values_[net];
        if (tap_ && tap_->net == net) value.faulty = stuck_;
        out.detected |= effect(value);
        out.potential |= value.good == Ternary::X || value.faulty == Ternary::X;
    }
    for (GateId id : reachableGates_) {
        const Gate& gate = circuit_.gates[id];
        const LogicPair output = values_[gate.output];
        if (output.good != Ternary::X && output.faulty != Ternary::X) continue;
        for (std::size_t pin = 0; pin < gate.inputs.size(); ++pin) {
            LogicPair input = values_[gate.inputs[pin]];
            if (branch_ && branch_->sink.gate == id && branch_->sink.pin == pin)
                input.faulty = stuck_;
            if (effect(input)) { out.dFrontier.push_back(id); break; }
        }
    }
}

// Memo entries: 0 unvisited, 1 in progress or known blocked, 2 observable.
bool IncrementalImplication::observable(NetId net, std::vector<char>& memo) const
{
    if (memo[net]) return memo[net] == 2;
    memo[net] = 1;
    if (circuit_.nets[net].isPrimaryOutput) { memo[net] = 2; return true; }
    for (const InputPin& pin : circuit_.nets[net].fanout) {
        const NetId next = circuit_.gates[pin.gate].output;
        const LogicPair value = values_[next];
        if (value.good != Ternary::X && value.faulty != Ternary::X && !effect(value)) continue;
        if (observable(next, memo)) { memo[net] = 2; return true; }
    }
    return false;
}

bool IncrementalImplication::anyFrontierObservable(const Snapshot& state,
                                                   std::vector<char>& memo) const
{
    memo.assign(circuit_.nets.size(), 0);
    for (GateId id : state.dFrontier)
        if (observable(circuit_.gates[id].output, memo)) return true;
    return false;
}

void IncrementalImplication::schedule(NetId net)
{
    for (const InputPin& pin : circuit_.nets[net].fanout) {
        if (queued_[pin.gate]) continue;
        queued_[pin.gate] = true;
        events_.push({position_[pin.gate], pin.gate});
    }
}

Ternary IncrementalImplication::evaluateSide(const Gate& gate, GateId id, bool faulty) const
{
    auto input = [&](std::size_t pin) {
        Ternary bit = faulty ? values_[gate.inputs[pin]].faulty :
                               values_[gate.inputs[pin]].good;
        if (faulty && branch_ && branch_->sink.gate == id &&
            branch_->sink.pin == pin) bit = stuck_;
        return bit;
    };
    if (gate.type == GateType::NOT) return invert(input(0));
    if (gate.type == GateType::BUFF) return input(0);
    if (gate.type == GateType::AND || gate.type == GateType::NAND ||
        gate.type == GateType::OR || gate.type == GateType::NOR) {
        const bool andGate = gate.type == GateType::AND || gate.type == GateType::NAND;
        const Ternary controlling = andGate ? Ternary::Zero : Ternary::One;
        const bool inverting = gate.type == GateType::NAND || gate.type == GateType::NOR;
        bool unknown = false;
        for (std::size_t pin = 0; pin < gate.inputs.size(); ++pin) {
            const Ternary bit = input(pin);
            if (bit == controlling)
                return inverting ? invert(controlling) : controlling;
            unknown |= bit == Ternary::X;
        }
        if (unknown) return Ternary::X;
        const Ternary other = invert(controlling);
        return inverting ? invert(other) : other;
    }
    bool parity = gate.type == GateType::XNOR;
    for (std::size_t pin = 0; pin < gate.inputs.size(); ++pin) {
        const Ternary bit = input(pin);
        if (bit == Ternary::X) return Ternary::X;
        parity ^= bit == Ternary::One;
    }
    return parity ? Ternary::One : Ternary::Zero;
}

LogicPair IncrementalImplication::evaluate(GateId id) const
{
    const Gate& gate = circuit_.gates[id];
    LogicPair output{evaluateSide(gate, id, false), evaluateSide(gate, id, true)};
    if (stem_ && stem_->net == gate.output) output.faulty = stuck_;
    return output;
}

} // namespace fatag::detail
