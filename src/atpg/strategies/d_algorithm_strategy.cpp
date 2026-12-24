#include "d_algorithm_strategy.hpp"

#include "domain/five_valued_logic.hpp"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <stdexcept>
#include <utility>
#include <vector>

namespace fatag {
namespace {

// A branch fault is represented by a virtual BUFF whose output is the fault
// site. This gives each kind of fault one stem on the search circuit, while
// preserving the original circuit and its PI order for result verification.
struct SearchCircuit {
    Circuit circuit;
    NetId faultNet;
};

SearchCircuit normalize(const Circuit& source, const Fault& fault)
{
    SearchCircuit result{source, 0};
    if (const auto* stem = std::get_if<NetStem>(&fault.site)) {
        result.faultNet = stem->net;
        return result;
    }
    const bool gateBranch = std::holds_alternative<GateInputBranch>(fault.site);
    const NetId original = gateBranch ? std::get<GateInputBranch>(fault.site).net :
        std::get<PrimaryOutputBranch>(fault.site).net;
    result.faultNet = result.circuit.nets.size();
    const GateId bufferId = result.circuit.gates.size();
    Net virtualNet;
    virtualNet.name = "$fault_branch";
    virtualNet.driver = bufferId;
    virtualNet.level = result.circuit.nets[original].level + 1;
    result.circuit.nets.push_back(std::move(virtualNet));
    result.circuit.gates.push_back({GateType::BUFF, result.faultNet, {original}, 0, 0});
    if (gateBranch) {
        const InputPin sink = std::get<GateInputBranch>(fault.site).sink;
        result.circuit.gates[sink.gate].inputs[sink.pin] = result.faultNet;
        auto position = std::find(result.circuit.topologicalOrder.begin(),
                                  result.circuit.topologicalOrder.end(), sink.gate);
        result.circuit.topologicalOrder.insert(position, bufferId);
    } else {
        auto& outputs = result.circuit.primaryOutputs;
        std::replace(outputs.begin(), outputs.end(), original, result.faultNet);
        result.circuit.topologicalOrder.push_back(bufferId);
    }
    return result;
}

bool fullyKnown(LogicPair value)
{ return value.good != Ternary::X && value.faulty != Ternary::X; }
bool effect(LogicPair value)
{ return fullyKnown(value) && value.good != value.faulty; }
char bitName(Ternary value)
{ return value == Ternary::Zero ? '0' : value == Ternary::One ? '1' : 'X'; }

std::vector<NetId> oddParityInputs(const Gate& gate)
{
    std::vector<NetId> odd;
    for (NetId net : gate.inputs) {
        const auto found = std::find(odd.begin(), odd.end(), net);
        if (found == odd.end()) odd.push_back(net);
        else odd.erase(found);
    }
    return odd;
}

struct SearchState {
    std::vector<LogicPair> values;
};

struct Frontier {
    std::vector<GateId> d;
    std::vector<GateId> j;
    bool observed = false;
};

using ComponentCover = std::vector<Ternary>;
struct CoverSet {
    std::vector<ComponentCover> values;
    bool truncated = false;
};

bool parityCoverCountExceeds(std::size_t independentInputs, std::size_t limit)
{
    if (independentInputs == 0) return false;
    const std::size_t freeBits = independentInputs - 1;
    return freeBits >= sizeof(std::size_t) * 8 ||
        (std::size_t{1} << freeBits) > limit;
}

// Minimal singular covers for one of the good/faulty circuit components.
// XOR parity requires every input; controlling gates leave unrelated pins X.
CoverSet componentCovers(GateType type, std::size_t pins, Ternary target)
{
    if (target == Ternary::X) return {{ComponentCover(pins, Ternary::X)}, false};
    if (type == GateType::NOT || type == GateType::NAND || type == GateType::NOR ||
        type == GateType::XNOR) target = invert(target);
    if (type == GateType::NOT || type == GateType::BUFF) return {{{target}}, false};
    if (type == GateType::AND || type == GateType::NAND ||
        type == GateType::OR || type == GateType::NOR) {
        const Ternary controlling = (type == GateType::AND || type == GateType::NAND)
            ? Ternary::Zero : Ternary::One;
        if (target != controlling) return {{ComponentCover(pins, invert(controlling))}, false};
        CoverSet covers;
        const std::size_t limit = std::min<std::size_t>(4096,
            std::max<std::size_t>(1, 1000000 / std::max<std::size_t>(1, pins)));
        for (std::size_t pin = 0; pin < pins && pin < limit; ++pin) {
            ComponentCover cover(pins, Ternary::X);
            cover[pin] = controlling;
            covers.values.push_back(std::move(cover));
        }
        covers.truncated = pins > limit;
        return covers;
    }
    CoverSet covers;
    ComponentCover assignment(pins, Ternary::Zero);
    const std::size_t limit = std::min<std::size_t>(4096,
        std::max<std::size_t>(1, 1000000 / std::max<std::size_t>(1, pins)));
    while (true) {
        bool parity = false;
        for (Ternary value : assignment) parity ^= value == Ternary::One;
        if (parity == (target == Ternary::One)) {
            covers.values.push_back(assignment);
            if (covers.values.size() >= limit) {
                covers.truncated = parityCoverCountExceeds(pins, limit);
                break;
            }
        }
        std::size_t bit = pins;
        while (bit > 0 && assignment[bit - 1] == Ternary::One) {
            assignment[--bit] = Ternary::Zero;
        }
        if (bit == 0) break;
        assignment[bit - 1] = Ternary::One;
    }
    return covers;
}

// XOR/XNOR covers are parity equations on distinct nets. An input repeated an
// even number of times cancels and never needs a value for this gate.
CoverSet parityCovers(const Gate& gate, const SearchState& state,
                      Ternary target, bool goodSide)
{
    if (target == Ternary::X)
        return {{ComponentCover(gate.inputs.size(), Ternary::X)}, false};
    bool parity = gate.type == GateType::XNOR;
    std::vector<NetId> unknown;
    for (NetId net : oddParityInputs(gate)) {
        const LogicPair value = state.values[net];
        const Ternary bit = goodSide ? value.good : value.faulty;
        if (bit == Ternary::X) unknown.push_back(net);
        else parity ^= bit == Ternary::One;
    }
    CoverSet result;
    if (unknown.empty()) {
        if (parity == (target == Ternary::One))
            result.values.emplace_back(gate.inputs.size(), Ternary::X);
        return result;
    }
    ComponentCover chosen(unknown.size(), Ternary::Zero);
    const std::size_t limit = std::min<std::size_t>(4096,
        std::max<std::size_t>(1, 1000000 / std::max<std::size_t>(1, gate.inputs.size())));
    while (true) {
        bool needed = parity ^ (target == Ternary::One);
        for (std::size_t i = 0; i + 1 < unknown.size(); ++i)
            needed ^= chosen[i] == Ternary::One;
        chosen.back() = needed ? Ternary::One : Ternary::Zero;
        ComponentCover cover(gate.inputs.size(), Ternary::X);
        for (std::size_t pin = 0; pin < gate.inputs.size(); ++pin)
            for (std::size_t i = 0; i < unknown.size(); ++i)
                if (gate.inputs[pin] == unknown[i]) cover[pin] = chosen[i];
        result.values.push_back(std::move(cover));
        if (result.values.size() >= limit) {
            result.truncated = parityCoverCountExceeds(unknown.size(), limit);
            break;
        }
        if (unknown.size() == 1) break;
        std::size_t bit = unknown.size() - 1;
        while (bit > 0 && chosen[bit - 1] == Ternary::One)
            chosen[--bit] = Ternary::Zero;
        if (bit == 0) break;
        chosen[bit - 1] = Ternary::One;
    }
    return result;
}

struct Solver {
    const Circuit& circuit;
    const NetId faultNet;
    const StuckAt stuck;
    const ATPGConfig& config;
    FaultATPGResult result;
    bool aborted = false;
    std::vector<std::vector<GateId>> fanout;
    std::vector<bool> primaryOutput;
    std::vector<std::size_t> cc0, cc1;

    void prepare()
    {
        const std::size_t n = circuit.nets.size();
        const std::size_t infinity = n + circuit.gates.size() + 1;
        fanout.resize(n);
        primaryOutput.assign(n, false);
        cc0.assign(n, 1);
        cc1.assign(n, 1);
        for (NetId net : circuit.primaryOutputs) {
            primaryOutput[net] = true;
        }
        for (GateId id : circuit.topologicalOrder) {
            const Gate& gate = circuit.gates[id];
            for (NetId input : gate.inputs) fanout[input].push_back(id);
            std::size_t zero = 1, one = 1;
            if (gate.type == GateType::NOT) {
                zero += cc1[gate.inputs[0]]; one += cc0[gate.inputs[0]];
            } else if (gate.type == GateType::BUFF) {
                zero += cc0[gate.inputs[0]]; one += cc1[gate.inputs[0]];
            } else if (gate.type == GateType::AND || gate.type == GateType::NAND) {
                std::size_t makeZero = infinity, makeOne = 0;
                for (NetId input : gate.inputs) {
                    makeZero = std::min(makeZero, cc0[input]);
                    makeOne += cc1[input];
                }
                zero += gate.type == GateType::AND ? makeZero : makeOne;
                one += gate.type == GateType::AND ? makeOne : makeZero;
            } else if (gate.type == GateType::OR || gate.type == GateType::NOR) {
                std::size_t makeZero = 0, makeOne = infinity;
                for (NetId input : gate.inputs) {
                    makeZero += cc0[input];
                    makeOne = std::min(makeOne, cc1[input]);
                }
                zero += gate.type == GateType::OR ? makeZero : makeOne;
                one += gate.type == GateType::OR ? makeOne : makeZero;
            } else {
                std::size_t even = 0, odd = infinity;
                for (NetId input : gate.inputs) {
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
    }

    bool hasXPath(const SearchState& state, NetId net, std::vector<char>& memo) const
    {
        if (memo[net]) return memo[net] == 2;
        if (primaryOutput[net]) { memo[net] = 2; return true; }
        memo[net] = 1;
        for (GateId id : fanout[net]) {
            const LogicPair value = state.values[circuit.gates[id].output];
            if (fullyKnown(value) && !effect(value)) continue;
            if (hasXPath(state, circuit.gates[id].output, memo)) {
                memo[net] = 2; return true;
            }
        }
        return false;
    }

    std::size_t coverCost(const SearchState& state, const Gate& gate,
                          const ComponentCover& cover, bool goodSide) const
    {
        std::size_t cost = 0;
        for (std::size_t pin = 0; pin < cover.size(); ++pin) {
            if (cover[pin] == Ternary::X) continue;
            const NetId net = gate.inputs[pin];
            const Ternary present = goodSide ? state.values[net].good : state.values[net].faulty;
            if (present == Ternary::X)
                cost += cover[pin] == Ternary::Zero ? cc0[net] : cc1[net];
        }
        return cost;
    }

    bool deadline() const
    {
        return (config.cpuDeadline && std::clock() >= config.cpuDeadline) ||
            (config.wallDeadline != std::chrono::steady_clock::time_point{} &&
             std::chrono::steady_clock::now() >= config.wallDeadline);
    }

    LogicPair gateOutput(const SearchState& state, const Gate& gate) const
    {
        LogicPair output;
        if (gate.type == GateType::XOR || gate.type == GateType::XNOR) {
            bool good = gate.type == GateType::XNOR;
            bool faulty = good;
            bool goodUnknown = false, faultyUnknown = false;
            for (NetId net : oddParityInputs(gate)) {
                const LogicPair input = state.values[net];
                goodUnknown |= input.good == Ternary::X;
                faultyUnknown |= input.faulty == Ternary::X;
                good ^= input.good == Ternary::One;
                faulty ^= input.faulty == Ternary::One;
            }
            output.good = goodUnknown ? Ternary::X : good ? Ternary::One : Ternary::Zero;
            output.faulty = faultyUnknown ? Ternary::X : faulty ? Ternary::One : Ternary::Zero;
        } else {
            std::vector<LogicPair> inputs;
            inputs.reserve(gate.inputs.size());
            for (NetId net : gate.inputs) inputs.push_back(state.values[net]);
            output = evaluateGate(gate.type, inputs);
        }
        if (gate.output == faultNet)
            output.faulty = stuck == StuckAt::Zero ? Ternary::Zero : Ternary::One;
        return output;
    }

    // Forward implication intersects each gate result with the current cube.
    // A fully known conflicting result rejects the cube immediately.
    bool imply(SearchState& state) const
    {
        for (GateId id : circuit.topologicalOrder) {
            const Gate& gate = circuit.gates[id];
            auto value = intersect(state.values[gate.output], gateOutput(state, gate));
            if (!value) return false;
            state.values[gate.output] = *value;
        }
        return true;
    }

    Frontier frontiers(const SearchState& state) const
    {
        Frontier found;
        for (NetId net : circuit.primaryOutputs)
            found.observed |= effect(state.values[net]);
        for (GateId id : circuit.topologicalOrder) {
            const Gate& gate = circuit.gates[id];
            const LogicPair desired = state.values[gate.output];
            const LogicPair actual = gateOutput(state, gate);
            if (desired.good != Ternary::X || desired.faulty != Ternary::X) {
                if ((desired.good != Ternary::X && actual.good == Ternary::X) ||
                    (desired.faulty != Ternary::X && actual.faulty == Ternary::X))
                    found.j.push_back(id);
            }
            if (!fullyKnown(desired) && !found.observed) {
                for (NetId input : gate.inputs) {
                    if (effect(state.values[input])) { found.d.push_back(id); break; }
                }
            }
        }
        return found;
    }

    // Combine singular good/faulty covers and intersect assignments on repeated
    // input nets. Every alternative compatible cover is explored.
    bool covers(const SearchState& state, GateId id, bool propagation)
    {
        const Gate& gate = circuit.gates[id];
        const LogicPair targets[] = {propagation ? pairOf(FiveValue::D) :
            state.values[gate.output], propagation ? pairOf(FiveValue::DBar) :
            state.values[gate.output]};
        for (std::size_t option = 0; option < (propagation ? 2U : 1U); ++option) {
            LogicPair target = targets[option];
            if (gate.output == faultNet) target.faulty = Ternary::X;
            const bool parityGate = gate.type == GateType::XOR || gate.type == GateType::XNOR;
            auto good = parityGate ? parityCovers(gate, state, target.good, true) :
                componentCovers(gate.type, gate.inputs.size(), target.good);
            auto faulty = parityGate ? parityCovers(gate, state, target.faulty, false) :
                componentCovers(gate.type, gate.inputs.size(), target.faulty);
            if (!propagation) {
                std::stable_sort(good.values.begin(), good.values.end(), [&](const auto& a, const auto& b) {
                    return coverCost(state, gate, a, true) < coverCost(state, gate, b, true);
                });
                std::stable_sort(faulty.values.begin(), faulty.values.end(), [&](const auto& a, const auto& b) {
                    return coverCost(state, gate, a, false) < coverCost(state, gate, b, false);
                });
            }
            for (int pass = 0; pass < 2; ++pass)
            for (const auto& goodCover : good.values) for (const auto& faultyCover : faulty.values) {
                if (deadline()) {
                    aborted = true; result.reason = "total time limit"; return false;
                }
                SearchState candidate = state;
                bool valid = true, changed = false;
                for (std::size_t pin = 0; pin < gate.inputs.size(); ++pin) {
                    const NetId net = gate.inputs[pin];
                    const LogicPair desired{goodCover[pin], faultyCover[pin]};
                    auto merged = intersect(candidate.values[net], desired);
                    if (!merged) { valid = false; break; }
                    changed |= !(candidate.values[net] == *merged);
                    candidate.values[net] = *merged;
                }
                if (!valid) continue;
                bool newEffect = false;
                for (NetId net : gate.inputs)
                    newEffect |= !effect(state.values[net]) && effect(candidate.values[net]);
                if (newEffect != (pass == 1)) continue;
                const LogicPair output = gateOutput(candidate, gate);
                auto merged = intersect(candidate.values[gate.output], output);
                if (!merged || !compatible(output, target) ||
                    (target.good != Ternary::X && output.good != target.good) ||
                    (target.faulty != Ternary::X && output.faulty != target.faulty)) continue;
                changed |= !(candidate.values[gate.output] == *merged);
                if (!changed) continue;
                candidate.values[gate.output] = *merged;
                if (result.backtracks >= config.backtrackLimit) {
                    aborted = true; result.reason = "backtrack limit"; return false;
                }
                FrontierChoice choice;
                choice.kind = propagation ? 'D' : 'J';
                choice.gate = circuit.nets[gate.output].name;
                choice.backtracksBefore = result.backtracks;
                for (Ternary bit : goodCover) choice.goodCover += bitName(bit);
                for (Ternary bit : faultyCover) choice.faultyCover += bitName(bit);
                ++result.frontierChoiceCounts[{choice.kind, choice.gate}];
                if (result.frontierTrace.size() == 2048) {
                    result.frontierTrace.erase(result.frontierTrace.begin(),
                        result.frontierTrace.begin() + 1024);
                    result.traceTruncated = true;
                }
                result.frontierTrace.push_back(std::move(choice));
                ++result.decisions;
                if (visit(std::move(candidate))) return true;
                if (aborted) return false;
                if (result.backtracks < config.backtrackLimit) ++result.backtracks;
            }
            if (good.truncated || faulty.truncated) {
                aborted = true;
                result.reason = "singular-cover search exceeded capacity";
                return false;
            }
        }
        return false;
    }

    bool visit(SearchState state)
    {
        if (deadline()) { aborted = true; result.reason = "total time limit"; return false; }
        for (NetId pi : circuit.primaryInputs) if (pi != faultNet) {
            LogicPair& value = state.values[pi];
            if (value.good != Ternary::X && value.faulty != Ternary::X &&
                value.good != value.faulty) return false;
            if (value.good == Ternary::X) value.good = value.faulty;
            if (value.faulty == Ternary::X) value.faulty = value.good;
        }
        if (!imply(state)) return false;
        const Frontier frontier = frontiers(state);
        // Justify every assigned gate output, including the activation D-cube,
        // before accepting a test. A PO effect alone is insufficient.
        if (frontier.observed && frontier.j.empty()) {
            std::string cube;
            for (NetId pi : circuit.primaryInputs) {
                const LogicPair value = state.values[pi];
                if (value.good == Ternary::X) cube += 'X';
                else cube += value.good == Ternary::One ? '1' : '0';
            }
            result.cube.bits = std::move(cube);
            return true;
        }
        // D-frontier choices propagate the discrepancy through one of all
        // currently available gates. Each compatible D-cube is explored.
        auto propagation = frontier.d;
        std::vector<char> xpathMemo(circuit.nets.size());
        std::stable_sort(propagation.begin(), propagation.end(), [&](GateId a, GateId b) {
            const NetId anet = circuit.gates[a].output, bnet = circuit.gates[b].output;
            const bool ax = hasXPath(state, anet, xpathMemo);
            const bool bx = hasXPath(state, bnet, xpathMemo);
            if (ax != bx) return ax;
            return false;
        });
        for (GateId id : propagation) {
            if (covers(state, id, true)) return true;
            if (aborted) return false;
        }
        // Justification follows propagation so its covers are evaluated under
        // the selected path constraints. It is still explored if no current
        // D-frontier choice succeeds.
        if (!frontier.j.empty()) return covers(state, frontier.j.front(), false);
        return false;
    }
};

} // namespace

FaultATPGResult DAlgorithmStrategy::generate(const Circuit& source, const Fault& fault,
                                             const ATPGConfig& config) const
{
    const auto started = std::chrono::steady_clock::now();
    SearchCircuit normalized = normalize(source, fault);
    Solver search{normalized.circuit, normalized.faultNet, fault.value, config};
    search.prepare();
    search.result.attempted = true;
    SearchState initial{std::vector<LogicPair>(normalized.circuit.nets.size())};
    initial.values[normalized.faultNet] = fault.value == StuckAt::Zero ?
        pairOf(FiveValue::D) : pairOf(FiveValue::DBar);
    const bool found = search.visit(std::move(initial));
    search.result.status = found ? FaultStatus::Detected :
        search.aborted ? FaultStatus::Aborted : FaultStatus::Undetectable;
    if (!config.retainFullTrace && search.result.status != FaultStatus::Aborted &&
        search.result.frontierTrace.size() > 32) {
        search.result.frontierTrace.erase(search.result.frontierTrace.begin(),
            search.result.frontierTrace.end() - 32);
        search.result.traceTruncated = true;
    }
    if (search.result.reason.empty()) search.result.reason = found ?
        "justified D-cube reached a primary output" : "D-cubes exhausted";
    search.result.seconds = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - started).count();
    return search.result;
}

} // namespace fatag
