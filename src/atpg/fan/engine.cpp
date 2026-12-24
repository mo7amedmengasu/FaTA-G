#include "engine.hpp"

#include <algorithm>

namespace fatag::fan {
namespace {

bool isEffect(LogicPair value)
{
    return value.good != Ternary::X && value.faulty != Ternary::X &&
           value.good != value.faulty;
}

bool known(LogicPair value)
{
    return value.good != Ternary::X && value.faulty != Ternary::X;
}

// An XOR input repeated an even number of times cancels from its parity.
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

bool isAndLike(GateType type)
{ return type == GateType::AND || type == GateType::NAND; }
bool isOrLike(GateType type)
{ return type == GateType::OR || type == GateType::NOR; }
bool isInverting(GateType type)
{ return type == GateType::NAND || type == GateType::NOR ||
         type == GateType::NOT || type == GateType::XNOR; }
bool isParity(GateType type)
{ return type == GateType::XOR || type == GateType::XNOR; }

} // namespace

void Structure::compute(const Circuit& circuit)
{
    const std::size_t n = circuit.nets.size();
    infinity = n + circuit.gates.size() + 1;
    cc0.assign(n, 1);
    cc1.assign(n, 1);
    distanceToOutput.assign(n, infinity);
    position.assign(circuit.gates.size(), 0);
    for (std::size_t i = 0; i < circuit.topologicalOrder.size(); ++i)
        position[circuit.topologicalOrder[i]] = i;

    for (GateId id : circuit.topologicalOrder) {
        const Gate& gate = circuit.gates[id];
        std::size_t zero = 1, one = 1;
        if (gate.type == GateType::NOT) {
            zero += cc1[gate.inputs[0]]; one += cc0[gate.inputs[0]];
        } else if (gate.type == GateType::BUFF) {
            zero += cc0[gate.inputs[0]]; one += cc1[gate.inputs[0]];
        } else if (isAndLike(gate.type)) {
            std::size_t cheapestZero = infinity, allOne = 0;
            for (NetId input : gate.inputs) {
                cheapestZero = std::min(cheapestZero, cc0[input]);
                allOne += cc1[input];
            }
            zero += gate.type == GateType::AND ? cheapestZero : allOne;
            one += gate.type == GateType::AND ? allOne : cheapestZero;
        } else if (isOrLike(gate.type)) {
            std::size_t allZero = 0, cheapestOne = infinity;
            for (NetId input : gate.inputs) {
                allZero += cc0[input];
                cheapestOne = std::min(cheapestOne, cc1[input]);
            }
            zero += gate.type == GateType::OR ? allZero : cheapestOne;
            one += gate.type == GateType::OR ? cheapestOne : allZero;
        } else {
            std::size_t even = 0, odd = infinity;
            for (NetId input : oddInputs(gate)) {
                const std::size_t nextEven = std::min(even + cc0[input], odd + cc1[input]);
                const std::size_t nextOdd = std::min(even + cc1[input], odd + cc0[input]);
                even = nextEven; odd = nextOdd;
            }
            zero += gate.type == GateType::XOR ? even : odd;
            one += gate.type == GateType::XOR ? odd : even;
        }
        cc0[gate.output] = std::min(zero, infinity);
        cc1[gate.output] = std::min(one, infinity);
    }

    for (auto it = circuit.topologicalOrder.rbegin();
         it != circuit.topologicalOrder.rend(); ++it) {
        const Gate& gate = circuit.gates[*it];
        for (NetId input : gate.inputs)
            distanceToOutput[input] =
                std::min(distanceToOutput[input], distanceToOutput[gate.output] + 1);
    }
    for (NetId output : circuit.primaryOutputs) distanceToOutput[output] = 0;

    // Bound lines are those reachable from a fanout branch.
    std::vector<char> bound(n, 0);
    std::vector<NetId> pending;
    for (NetId net = 0; net < n; ++net) {
        if (circuit.nets[net].fanoutCount() <= 1) continue;
        for (const InputPin& pin : circuit.nets[net].fanout) {
            const NetId driven = circuit.gates[pin.gate].output;
            if (bound[driven]) continue;
            bound[driven] = 1;
            pending.push_back(driven);
        }
    }
    for (std::size_t i = 0; i < pending.size(); ++i)
        for (const InputPin& pin : circuit.nets[pending[i]].fanout) {
            const NetId driven = circuit.gates[pin.gate].output;
            if (bound[driven]) continue;
            bound[driven] = 1;
            pending.push_back(driven);
        }

    lineType.assign(n, LineType::Free);
    for (NetId net = 0; net < n; ++net) {
        if (bound[net]) { lineType[net] = LineType::Bound; continue; }
        bool drivesBound = circuit.nets[net].isPrimaryOutput;
        for (const InputPin& pin : circuit.nets[net].fanout)
            if (bound[circuit.gates[pin.gate].output]) { drivesBound = true; break; }
        if (drivesBound) lineType[net] = LineType::Head;
    }
}

Engine::Engine(const Circuit& circuit, const Fault& fault, const Structure& structure)
    : circuit_(circuit), structure_(structure),
      stem_(std::get_if<NetStem>(&fault.site)),
      branch_(std::get_if<GateInputBranch>(&fault.site)),
      tap_(std::get_if<PrimaryOutputBranch>(&fault.site)),
      stuck_(fault.value == StuckAt::Zero ? Ternary::Zero : Ternary::One),
      site_(stem_ ? stem_->net : branch_ ? branch_->net :
            std::get<PrimaryOutputBranch>(fault.site).net)
{
}

bool Engine::prepare()
{
    const std::size_t n = circuit_.nets.size();
    value_.assign(n, {});
    inCone_.assign(n, 0);
    queued_.assign(circuit_.gates.size(), 0);
    inDPool_.assign(circuit_.gates.size(), 0);
    inJPool_.assign(circuit_.gates.size(), 0);
    xpathMemo_.assign(n, 0);

    // The cone is where the two sides may differ. A primary-output tap has no
    // cone at all: it changes only the value observed at that one output.
    if (!tap_) {
        const NetId origin = stem_ ? stem_->net : circuit_.gates[branch_->sink.gate].output;
        std::vector<NetId> pending{origin};
        inCone_[origin] = 1;
        for (std::size_t i = 0; i < pending.size(); ++i)
            for (const InputPin& pin : circuit_.nets[pending[i]].fanout) {
                const NetId driven = circuit_.gates[pin.gate].output;
                if (inCone_[driven]) continue;
                inCone_[driven] = 1;
                pending.push_back(driven);
            }
        bool reachesOutput = false;
        for (NetId output : circuit_.primaryOutputs)
            if (inCone_[output]) { reachesOutput = true; break; }
        if (!reachesOutput) return false;
    }

    // Activating the fault requires the opposite value on the good side.
    const Ternary activate = stuck_ == Ternary::Zero ? Ternary::One : Ternary::Zero;
    // Only a stem carries the stuck value on the net itself. A branch feeds one
    // pin and a tap feeds one output, so their site lies outside the cone and
    // holds a single value; the difference appears where the pin is read.
    if (stem_) {
        if (!set(site_, {activate, stuck_})) return false;
    } else if (!set(site_, {activate, activate})) {
        return false;
    }
    return propagate();
}

void Engine::restore(Mark mark)
{
    while (trail_.size() > mark.trail) {
        const auto entry = trail_.back();
        value_[entry.first] = entry.second;
        trail_.pop_back();
    }
    while (dPool_.size() > mark.dPool) { inDPool_[dPool_.back()] = 0; dPool_.pop_back(); }
    while (jPool_.size() > mark.jPool) { inJPool_[jPool_.back()] = 0; jPool_.pop_back(); }
    conflict_ = false;
    detected_ = false;
    for (NetId output : circuit_.primaryOutputs) {
        LogicPair v = value_[output];
        if (tap_ && tap_->net == output) v.faulty = stuck_;
        if (isEffect(v)) { detected_ = true; break; }
    }
}

bool Engine::set(NetId net, LogicPair wanted)
{
    LogicPair current = value_[net];
    auto merged = intersect(current, wanted);
    if (!merged) { conflict_ = true; return false; }
    // Outside the cone the circuit is fault-free, so one side determines both.
    if (!inCone_[net]) {
        const Ternary bit = merged->good != Ternary::X ? merged->good : merged->faulty;
        merged = LogicPair{bit, bit};
    }
    if (*merged == current) return true;
    trail_.push_back({net, current});
    value_[net] = *merged;
    if (circuit_.nets[net].isPrimaryOutput) {
        LogicPair v = *merged;
        if (tap_ && tap_->net == net) v.faulty = stuck_;
        if (isEffect(v)) detected_ = true;
    }
    scheduleAround(net);
    return true;
}

void Engine::schedule(GateId gate)
{
    if (queued_[gate]) return;
    queued_[gate] = 1;
    queue_.push_back(gate);
}

void Engine::scheduleAround(NetId net)
{
    if (const auto driver = circuit_.nets[net].driver) schedule(*driver);
    for (const InputPin& pin : circuit_.nets[net].fanout) schedule(pin.gate);
}

bool Engine::propagate()
{
    while (!queue_.empty()) {
        const GateId gate = queue_.back();
        queue_.pop_back();
        queued_[gate] = 0;
        if (!implyGate(gate)) {
            for (GateId pending : queue_) queued_[pending] = 0;
            queue_.clear();
            return false;
        }
    }
    return !conflict_;
}

Ternary Engine::inputBit(const Gate& gate, GateId id, std::size_t pin, bool faulty) const
{
    if (faulty && branch_ && branch_->sink.gate == id && branch_->sink.pin == pin)
        return stuck_;
    const LogicPair v = value_[gate.inputs[pin]];
    return faulty ? v.faulty : v.good;
}

Ternary Engine::forwardSide(const Gate& gate, GateId id, bool faulty) const
{
    if (gate.type == GateType::NOT) return invert(inputBit(gate, id, 0, faulty));
    if (gate.type == GateType::BUFF) return inputBit(gate, id, 0, faulty);
    if (isParity(gate.type)) {
        bool parity = gate.type == GateType::XNOR;
        for (std::size_t pin = 0; pin < gate.inputs.size(); ++pin) {
            const Ternary bit = inputBit(gate, id, pin, faulty);
            if (bit == Ternary::X) return Ternary::X;
            parity ^= bit == Ternary::One;
        }
        return parity ? Ternary::One : Ternary::Zero;
    }
    const Ternary controlling = isAndLike(gate.type) ? Ternary::Zero : Ternary::One;
    const bool inverting = isInverting(gate.type);
    bool unknown = false;
    for (std::size_t pin = 0; pin < gate.inputs.size(); ++pin) {
        const Ternary bit = inputBit(gate, id, pin, faulty);
        if (bit == controlling) return inverting ? invert(controlling) : controlling;
        unknown |= bit == Ternary::X;
    }
    if (unknown) return Ternary::X;
    const Ternary other = invert(controlling);
    return inverting ? invert(other) : other;
}

// Deduces input values forced by a known output on one side. Only assignments
// that are the unique way to produce the output are made, so this never guesses.
bool Engine::backwardSide(const Gate& gate, GateId id, bool faulty)
{
    const LogicPair outputValue = value_[gate.output];
    const Ternary target = faulty ? outputValue.faulty : outputValue.good;
    if (target == Ternary::X) return true;

    auto assign = [&](std::size_t pin, Ternary bit) {
        // A branch-faulted pin is driven by the stuck value on the faulty side,
        // so nothing can be deduced back through it.
        if (faulty && branch_ && branch_->sink.gate == id && branch_->sink.pin == pin)
            return true;
        LogicPair wanted;
        if (faulty) wanted = {Ternary::X, bit}; else wanted = {bit, Ternary::X};
        return set(gate.inputs[pin], wanted);
    };

    if (gate.type == GateType::NOT) return assign(0, invert(target));
    if (gate.type == GateType::BUFF) return assign(0, target);

    if (isParity(gate.type)) {
        // With exactly one unknown odd-parity input, its value follows.
        bool parity = gate.type == GateType::XNOR;
        std::size_t unknownPin = gate.inputs.size();
        std::size_t unknownCount = 0;
        const auto odd = oddInputs(gate);
        for (std::size_t pin = 0; pin < gate.inputs.size(); ++pin) {
            if (std::find(odd.begin(), odd.end(), gate.inputs[pin]) == odd.end()) continue;
            const Ternary bit = inputBit(gate, id, pin, faulty);
            if (bit == Ternary::X) { ++unknownCount; unknownPin = pin; }
            else parity ^= bit == Ternary::One;
        }
        if (unknownCount != 1) return true;
        const bool wantOne = parity != (target == Ternary::One);
        return assign(unknownPin, wantOne ? Ternary::One : Ternary::Zero);
    }

    const Ternary controlling = isAndLike(gate.type) ? Ternary::Zero : Ternary::One;
    const Ternary inputTarget = isInverting(gate.type) ? invert(target) : target;
    if (inputTarget != controlling) {
        // Every input must hold the non-controlling value.
        for (std::size_t pin = 0; pin < gate.inputs.size(); ++pin)
            if (!assign(pin, invert(controlling))) return false;
        return true;
    }
    // One input must be controlling; it is forced only when all others are not.
    std::size_t candidate = gate.inputs.size();
    std::size_t unknownCount = 0;
    for (std::size_t pin = 0; pin < gate.inputs.size(); ++pin) {
        const Ternary bit = inputBit(gate, id, pin, faulty);
        if (bit == controlling) return true; // Already satisfied.
        if (bit == Ternary::X) { ++unknownCount; candidate = pin; }
    }
    if (unknownCount != 1) return true;
    return assign(candidate, controlling);
}

bool Engine::implyGate(GateId id)
{
    const Gate& gate = circuit_.gates[id];
    const Ternary good = forwardSide(gate, id, false);
    Ternary faulty = inCone_[gate.output] ? forwardSide(gate, id, true) : good;
    if (stem_ && stem_->net == gate.output) faulty = stuck_;
    if (!set(gate.output, {good, faulty})) return false;
    if (!backwardSide(gate, id, false)) return false;
    if (inCone_[gate.output] && !(stem_ && stem_->net == gate.output))
        if (!backwardSide(gate, id, true)) return false;
    noteFrontiers(id);
    return true;
}

void Engine::noteFrontiers(GateId id)
{
    const Gate& gate = circuit_.gates[id];
    const LogicPair output = value_[gate.output];

    if (!known(output) && !inDPool_[id]) {
        for (std::size_t pin = 0; pin < gate.inputs.size(); ++pin) {
            LogicPair input = value_[gate.inputs[pin]];
            if (branch_ && branch_->sink.gate == id && branch_->sink.pin == pin)
                input.faulty = stuck_;
            if (isEffect(input)) { inDPool_[id] = 1; dPool_.push_back(id); break; }
        }
    }
    // A bound gate whose output is assigned but whose inputs do not yet imply
    // it still owes a justification; free lines are justified at the end.
    if (structure_.lineType[gate.output] == LineType::Bound && !inJPool_[id]) {
        const bool goodOpen = output.good != Ternary::X &&
                              forwardSide(gate, id, false) == Ternary::X;
        const bool faultyOpen = inCone_[gate.output] && output.faulty != Ternary::X &&
                                forwardSide(gate, id, true) == Ternary::X;
        if (goodOpen || faultyOpen) {
            inJPool_[id] = 1;
            jPool_.push_back(id);
        }
    }
}

const std::vector<GateId>& Engine::dFrontier()
{
    dView_.clear();
    for (GateId id : dPool_) {
        const Gate& gate = circuit_.gates[id];
        if (known(value_[gate.output])) continue;
        for (std::size_t pin = 0; pin < gate.inputs.size(); ++pin) {
            LogicPair input = value_[gate.inputs[pin]];
            if (branch_ && branch_->sink.gate == id && branch_->sink.pin == pin)
                input.faulty = stuck_;
            if (isEffect(input)) { dView_.push_back(id); break; }
        }
    }
    return dView_;
}

const std::vector<GateId>& Engine::unjustified()
{
    jView_.clear();
    for (GateId id : jPool_) {
        const Gate& gate = circuit_.gates[id];
        const LogicPair output = value_[gate.output];
        const bool goodOpen = output.good != Ternary::X &&
                              forwardSide(gate, id, false) == Ternary::X;
        const bool faultyOpen = inCone_[gate.output] && output.faulty != Ternary::X &&
                                forwardSide(gate, id, true) == Ternary::X;
        if (goodOpen || faultyOpen) jView_.push_back(id);
    }
    return jView_;
}

// Iterative so that circuit depth, which can run to tens of thousands of gates
// on a pathological netlist, costs heap rather than call stack.
// Memo entries: 0 unvisited, 1 expanded, 2 observable, 3 known blocked.
bool Engine::observable(NetId net)
{
    if (xpathMemo_[net] >= 2) return xpathMemo_[net] == 2;
    if (xpathMemo_[net] == 1) return false; // Already on the path being expanded.

    walkStack_.clear();
    walkStack_.push_back({net, 0});
    xpathMemo_[net] = 1;
    while (!walkStack_.empty()) {
        auto& frame = walkStack_.back();
        const NetId current = frame.first;
        if (circuit_.nets[current].isPrimaryOutput) {
            xpathMemo_[current] = 2;
            walkStack_.pop_back();
            if (!walkStack_.empty()) xpathMemo_[walkStack_.back().first] = 2;
            continue;
        }
        if (frame.second >= circuit_.nets[current].fanout.size()) {
            if (xpathMemo_[current] == 1) xpathMemo_[current] = 3;
            walkStack_.pop_back();
            if (!walkStack_.empty() && xpathMemo_[current] == 2)
                xpathMemo_[walkStack_.back().first] = 2;
            continue;
        }
        const NetId next =
            circuit_.gates[circuit_.nets[current].fanout[frame.second++].gate].output;
        const LogicPair v = value_[next];
        if (known(v) && !isEffect(v)) continue;      // This branch is blocked.
        if (xpathMemo_[next] == 2) { xpathMemo_[current] = 2; }
        else if (xpathMemo_[next] == 0) {
            xpathMemo_[next] = 1;
            walkStack_.push_back({next, 0});
        }
        // A 1 (on the current path) or 3 (blocked) needs no further work.
        if (xpathMemo_[current] == 2) {
            walkStack_.pop_back();
            if (!walkStack_.empty()) xpathMemo_[walkStack_.back().first] = 2;
        }
    }
    return xpathMemo_[net] == 2;
}

bool Engine::frontierObservable()
{
    std::fill(xpathMemo_.begin(), xpathMemo_.end(), 0);
    for (GateId id : dFrontier())
        if (observable(circuit_.gates[id].output)) return true;
    return false;
}

bool Engine::decide(NetId net, Ternary bit)
{
    if (!set(net, {bit, bit})) return false;
    return propagate();
}

// The fanin cone of a free line is a fanout-free tree rooted at primary inputs,
// so walking it backwards and taking any one justification per gate always
// succeeds and can never disturb a value outside the cone.
std::string Engine::justifyFreeLines()
{
    std::vector<NetId> stack;
    for (NetId net = 0; net < circuit_.nets.size(); ++net)
        if (structure_.lineType[net] != LineType::Bound && value_[net].good != Ternary::X)
            stack.push_back(net);

    while (!stack.empty()) {
        const NetId net = stack.back();
        stack.pop_back();
        const auto driver = circuit_.nets[net].driver;
        if (!driver) continue;
        const Gate& gate = circuit_.gates[*driver];
        const Ternary target = value_[net].good;
        if (target == Ternary::X) continue;

        auto force = [&](std::size_t pin, Ternary bit) {
            const NetId input = gate.inputs[pin];
            if (value_[input].good != Ternary::X) return;
            trail_.push_back({input, value_[input]});
            value_[input] = {bit, bit};
            stack.push_back(input);
        };

        if (gate.type == GateType::NOT) { force(0, invert(target)); continue; }
        if (gate.type == GateType::BUFF) { force(0, target); continue; }
        if (isParity(gate.type)) {
            bool parity = gate.type == GateType::XNOR;
            std::vector<std::size_t> unknown;
            for (std::size_t pin = 0; pin < gate.inputs.size(); ++pin) {
                const Ternary bit = value_[gate.inputs[pin]].good;
                if (bit == Ternary::X) unknown.push_back(pin);
                else parity ^= bit == Ternary::One;
            }
            for (std::size_t i = 0; i + 1 < unknown.size(); ++i) {
                force(unknown[i], Ternary::Zero);
                parity ^= false;
            }
            if (!unknown.empty())
                force(unknown.back(), parity != (target == Ternary::One) ?
                      Ternary::One : Ternary::Zero);
            continue;
        }
        const Ternary controlling = isAndLike(gate.type) ? Ternary::Zero : Ternary::One;
        const Ternary inputTarget = isInverting(gate.type) ? invert(target) : target;
        if (inputTarget != controlling) {
            for (std::size_t pin = 0; pin < gate.inputs.size(); ++pin)
                force(pin, invert(controlling));
            continue;
        }
        bool satisfied = false;
        for (std::size_t pin = 0; pin < gate.inputs.size(); ++pin)
            if (value_[gate.inputs[pin]].good == controlling) { satisfied = true; break; }
        if (satisfied) continue;
        // Pick the cheapest input to drive to the controlling value.
        std::size_t best = gate.inputs.size();
        std::size_t bestCost = structure_.infinity + 1;
        for (std::size_t pin = 0; pin < gate.inputs.size(); ++pin) {
            if (value_[gate.inputs[pin]].good != Ternary::X) continue;
            const std::size_t cost = controlling == Ternary::Zero ?
                structure_.cc0[gate.inputs[pin]] : structure_.cc1[gate.inputs[pin]];
            if (cost < bestCost) { bestCost = cost; best = pin; }
        }
        if (best != gate.inputs.size()) force(best, controlling);
    }

    std::string cube;
    for (NetId pi : circuit_.primaryInputs) {
        const Ternary bit = value_[pi].good;
        cube += bit == Ternary::X ? 'X' : bit == Ternary::One ? '1' : '0';
    }
    return cube;
}

} // namespace fatag::fan
