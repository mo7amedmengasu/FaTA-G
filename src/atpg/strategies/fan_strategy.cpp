#include "fan_strategy.hpp"

#include "atpg/fan/engine.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace fatag {
namespace {

using fan::Engine;
using fan::LineType;
using fan::Structure;

struct Objective {
    NetId net;
    Ternary value;
    std::size_t weight;
};

struct Decision {
    NetId net;
    Ternary preferred;
};

struct Solver {
    const Circuit& circuit;
    const Fault& fault;
    const ATPGConfig& config;
    const Structure& structure;
    Engine engine;
    FaultATPGResult result;
    bool aborted = false;

    // Multiple-backtrace vote counters, indexed by net.
    std::vector<std::size_t> zeroVotes, oneVotes;
    std::vector<NetId> voted;
    std::vector<Objective> goals;
    std::vector<int> dominatorCache;

    Solver(const Circuit& c, const Fault& f, const ATPGConfig& cfg, const Structure& s)
        : circuit(c), fault(f), config(cfg), structure(s), engine(c, f, s)
    {
        zeroVotes.assign(circuit.nets.size(), 0);
        oneVotes.assign(circuit.nets.size(), 0);
        dominatorCache.assign(circuit.nets.size(), -2);
    }

    bool expired() const
    {
        return (config.cpuDeadline && std::clock() >= config.cpuDeadline) ||
            (config.wallDeadline != std::chrono::steady_clock::time_point{} &&
             std::chrono::steady_clock::now() >= config.wallDeadline);
    }

    bool outputPathAvoids(NetId source, GateId blocked) const
    {
        std::vector<char> seen(circuit.nets.size());
        std::vector<NetId> pending{source};
        for (std::size_t i = 0; i < pending.size(); ++i) {
            const NetId net = pending[i];
            if (seen[net]) continue;
            seen[net] = 1;
            if (circuit.nets[net].isPrimaryOutput) return true;
            for (const InputPin& pin : circuit.nets[net].fanout)
                if (pin.gate != blocked) pending.push_back(circuit.gates[pin.gate].output);
        }
        return false;
    }

    // A static dominator lies on every output path from this fanout stem.
    std::optional<GateId> staticDominator(NetId source)
    {
        if (dominatorCache[source] != -2)
            return dominatorCache[source] < 0 ? std::nullopt :
                std::optional<GateId>(static_cast<GateId>(dominatorCache[source]));
        dominatorCache[source] = -1;
        if (circuit.nets[source].isPrimaryOutput) return std::nullopt;
        std::vector<GateId> branches;
        for (const InputPin& pin : circuit.nets[source].fanout)
            if (std::find(branches.begin(), branches.end(), pin.gate) == branches.end())
                branches.push_back(pin.gate);
        if (branches.size() < 2 || branches.size() > 63) return std::nullopt;
        std::vector<std::uint64_t> masks(circuit.nets.size());
        for (std::size_t i = 0; i < branches.size(); ++i)
            masks[circuit.gates[branches[i]].output] |= std::uint64_t{1} << i;
        for (GateId id : circuit.topologicalOrder) {
            const NetId output = circuit.gates[id].output;
            if (!masks[output]) continue;
            for (const InputPin& pin : circuit.nets[output].fanout)
                masks[circuit.gates[pin.gate].output] |= masks[output];
        }
        const std::uint64_t all = (std::uint64_t{1} << branches.size()) - 1;
        for (GateId id : circuit.topologicalOrder) {
            if (masks[circuit.gates[id].output] != all) continue;
            if (outputPathAvoids(source, id)) continue;
            dominatorCache[source] = static_cast<int>(id);
            return id;
        }
        return std::nullopt;
    }

    void sensitize(const Gate& gate, std::size_t weight)
    {
        Ternary noncontrolling = Ternary::X;
        if (gate.type == GateType::AND || gate.type == GateType::NAND)
            noncontrolling = Ternary::One;
        if (gate.type == GateType::OR || gate.type == GateType::NOR)
            noncontrolling = Ternary::Zero;
        if (noncontrolling == Ternary::X) return; // Parity gates constrain nothing.
        for (NetId input : gate.inputs)
            if (engine.value(input).good == Ternary::X)
                goals.push_back({input, noncontrolling, weight});
    }

    // Initial objectives: justify a bound line that owes one, otherwise drive
    // the fault effect through the D-frontier gate closest to an output.
    // A justification target already carries a value, so backtrace has to
    // descend through its driving gate rather than stop on the line itself.
    bool justificationObjectives()
    {
        bool any = false;
        for (GateId id : engine.unjustified()) {
            const Gate& gate = circuit.gates[id];
            const Ternary target = engine.value(gate.output).good;
            if (target == Ternary::X) continue;
            backtraceGateImpl(gate, target, 4, 0);
            any = true;
        }
        return any;
    }

    void objectives()
    {
        goals.clear();
        const auto& frontier = engine.dFrontier();
        if (frontier.empty()) return;
        GateId selected = frontier.front();
        for (GateId id : frontier)
            if (structure.distanceToOutput[circuit.gates[id].output] <
                structure.distanceToOutput[circuit.gates[selected].output])
                selected = id;
        const Gate& gate = circuit.gates[selected];
        sensitize(gate, 3);
        if (frontier.size() != 1) return;
        // Unique-path sensitization: with one D-frontier gate left, the side
        // inputs of every gate the effect must pass through are joint objectives.
        NetId net = gate.output;
        while (!circuit.nets[net].isPrimaryOutput) {
            std::optional<GateId> next;
            if (circuit.nets[net].fanout.size() == 1) next = circuit.nets[net].fanout[0].gate;
            else next = staticDominator(net);
            if (!next) break;
            const Gate& onward = circuit.gates[*next];
            const LogicPair value = engine.value(onward.output);
            if (value.good != Ternary::X && value.faulty != Ternary::X) break;
            sensitize(onward, 2);
            net = onward.output;
        }
    }

    void vote(NetId net, Ternary target, std::size_t weight)
    {
        if (zeroVotes[net] == 0 && oneVotes[net] == 0) voted.push_back(net);
        (target == Ternary::Zero ? zeroVotes[net] : oneVotes[net]) += weight;
    }

    // FAN's multiple backtrace: walk objectives back together, stopping at head
    // lines rather than at primary inputs, so the free region is never searched.
    void backtrace(NetId net, Ternary target, std::size_t weight, std::size_t depth = 0)
    {
        if (depth > circuit.nets.size() || target == Ternary::X) return;
        if (engine.value(net).good != Ternary::X) return;
        if (structure.lineType[net] != LineType::Bound) { vote(net, target, weight); return; }

        const auto driver = circuit.nets[net].driver;
        if (!driver) { vote(net, target, weight); return; }
        if (circuit.nets[net].fanoutCount() > 1) ++weight;
        backtraceGateImpl(circuit.gates[*driver], target, weight, depth);
    }

    void backtraceGateImpl(const Gate& gate, Ternary target, std::size_t weight, std::size_t depth)
    {
        if (depth > circuit.nets.size() || target == Ternary::X) return;
        if (gate.type == GateType::NOT) {
            backtrace(gate.inputs[0], invert(target), weight, depth + 1); return;
        }
        if (gate.type == GateType::BUFF) {
            backtrace(gate.inputs[0], target, weight, depth + 1); return;
        }
        Ternary inputTarget = target;
        if (gate.type == GateType::NAND || gate.type == GateType::NOR ||
            gate.type == GateType::XNOR) inputTarget = invert(target);
        if (gate.type == GateType::XOR || gate.type == GateType::XNOR) {
            bool parity = false;
            std::vector<NetId> unknown;
            for (NetId input : gate.inputs) {
                const Ternary bit = engine.value(input).good;
                if (bit == Ternary::X) unknown.push_back(input);
                else parity ^= bit == Ternary::One;
            }
            // XNOR inverts the parity its inputs must carry, so the goal for
            // the last unknown input follows `inputTarget`, not `target`.
            for (std::size_t i = 0; i < unknown.size(); ++i) {
                Ternary value = structure.cc0[unknown[i]] <= structure.cc1[unknown[i]] ?
                    Ternary::Zero : Ternary::One;
                if (i + 1 == unknown.size())
                    value = (parity != (inputTarget == Ternary::One)) ?
                        Ternary::One : Ternary::Zero;
                else parity ^= value == Ternary::One;
                backtrace(unknown[i], value, weight, depth + 1);
            }
            return;
        }
        const Ternary controlling =
            (gate.type == GateType::AND || gate.type == GateType::NAND) ?
            Ternary::Zero : Ternary::One;
        if (inputTarget != controlling) {
            for (NetId input : gate.inputs)
                backtrace(input, invert(controlling), weight, depth + 1);
            return;
        }
        NetId easiest = circuit.nets.size();
        std::size_t best = std::numeric_limits<std::size_t>::max();
        for (NetId input : gate.inputs) {
            if (engine.value(input).good != Ternary::X) continue;
            const std::size_t cost = controlling == Ternary::Zero ?
                structure.cc0[input] : structure.cc1[input];
            if (cost < best) { best = cost; easiest = input; }
        }
        if (easiest != circuit.nets.size())
            backtrace(easiest, controlling, weight, depth + 1);
    }

    std::optional<Decision> choose()
    {
        for (NetId net : voted) { zeroVotes[net] = 0; oneVotes[net] = 0; }
        voted.clear();
        // Justification comes first: an assigned bound line that nothing implies
        // must be resolved before the effect is worth driving further.
        if (!justificationObjectives()) {
            objectives();
            for (const Objective& goal : goals) backtrace(goal.net, goal.value, goal.weight);
        }

        std::optional<Decision> best;
        std::size_t bestTotal = 0, bestMargin = 0;
        for (NetId net : voted) {
            if (engine.value(net).good != Ternary::X) continue;
            const std::size_t zero = zeroVotes[net], one = oneVotes[net];
            const std::size_t total = zero + one;
            const std::size_t margin = std::max(zero, one) - std::min(zero, one);
            if (total > bestTotal || (total == bestTotal && margin > bestMargin)) {
                best = Decision{net, one >= zero ? Ternary::One : Ternary::Zero};
                bestTotal = total; bestMargin = margin;
            }
        }
        if (best) return best;

        // Nothing to backtrace from: split on any undecided head line so an
        // exhausted search is still a sound redundancy proof.
        for (NetId net = 0; net < circuit.nets.size(); ++net) {
            if (structure.lineType[net] == LineType::Bound) continue;
            if (engine.value(net).good != Ternary::X) continue;
            if (circuit.nets[net].driver && structure.lineType[net] != LineType::Head) continue;
            return Decision{net, structure.cc1[net] < structure.cc0[net] ?
                            Ternary::One : Ternary::Zero};
        }
        return std::nullopt;
    }

    bool visit()
    {
        if (expired()) { aborted = true; result.reason = "total time limit"; return false; }
        if (engine.detected() && engine.unjustified().empty()) return true;
        if (!engine.detected()) {
            if (engine.dFrontier().empty()) return false;
            if (!engine.frontierObservable()) return false;
        }
        const auto decision = choose();
        if (!decision) return false;

        for (Ternary bit : {decision->preferred, invert(decision->preferred)}) {
            if (result.backtracks >= config.backtrackLimit) {
                aborted = true; result.reason = "backtrack limit"; return false;
            }
            const auto mark = engine.checkpoint();
            ++result.decisions;
            if (engine.decide(decision->net, bit) && visit()) return true;
            engine.restore(mark);
            if (aborted) return false;
            if (result.backtracks < config.backtrackLimit) ++result.backtracks;
        }
        return false;
    }
};

// Structure::compute classifies lines from the fault-free circuit alone, so a
// free or head line may still lie inside the fault's output cone. Such a line
// has to carry the fault effect, but backtrace stops on free and head lines and
// Engine::decide asserts a single value there, unifying the good and faulty
// sides. That rules out both D and D-bar, both polarities of the decision then
// conflict, and the search reports a testable fault as redundant.
//
// Reclassifying the cone as bound keeps the search out of it. The result is
// specific to one fault, so it must only ever be applied to a Structure owned
// by this call -- never to a shared or cached copy.
void bindFaultCone(const Circuit& circuit, const Fault& fault, Structure& structure)
{
    // A primary-output tap drives no gate, so it has no cone to speak of.
    if (std::get_if<PrimaryOutputBranch>(&fault.site)) return;
    const auto* stem = std::get_if<NetStem>(&fault.site);
    const auto* branch = std::get_if<GateInputBranch>(&fault.site);
    // A branch fault corrupts one pin only, so its cone starts at the output of
    // the gate it feeds; the stem itself stays outside and keeps one value.
    const NetId origin = stem ? stem->net : circuit.gates[branch->sink.gate].output;

    // Tracked separately from lineType: a cone net that compute() already called
    // bound still has to be walked through, or the cone would stop short.
    std::vector<char> inCone(circuit.nets.size(), 0);
    std::vector<NetId> cone{origin};
    inCone[origin] = 1;
    for (std::size_t i = 0; i < cone.size(); ++i)
        for (const InputPin& pin : circuit.nets[cone[i]].fanout) {
            const NetId driven = circuit.gates[pin.gate].output;
            if (inCone[driven]) continue;
            inCone[driven] = 1;
            cone.push_back(driven);
        }
    for (NetId net : cone) structure.lineType[net] = LineType::Bound;

    // A free line feeding a gate that has just become bound is now a head line:
    // the search may still decide on it, and justification stops there.
    for (NetId net = 0; net < circuit.nets.size(); ++net) {
        if (structure.lineType[net] != LineType::Free) continue;
        for (const InputPin& pin : circuit.nets[net].fanout)
            if (structure.lineType[circuit.gates[pin.gate].output] == LineType::Bound) {
                structure.lineType[net] = LineType::Head;
                break;
            }
    }
}

} // namespace

FaultATPGResult FANStrategy::generate(const Circuit& circuit, const Fault& fault,
                                      const ATPGConfig& config) const
{
    const auto started = std::chrono::steady_clock::now();
    Structure structure;
    structure.compute(circuit);
    // `structure` is local to this call, so narrowing it to this fault is safe.
    bindFaultCone(circuit, fault, structure);

    FaultATPGResult result;
    result.attempted = true;
    Solver solver(circuit, fault, config, structure);
    bool found = false;
    if (solver.engine.prepare()) found = solver.visit();

    result = std::move(solver.result);
    result.attempted = true;
    result.status = found ? FaultStatus::Detected :
        solver.aborted ? FaultStatus::Aborted : FaultStatus::Undetectable;
    if (found) result.cube.bits = solver.engine.justifyFreeLines();
    if (result.reason.empty()) result.reason = found ?
        "fault effect reached a primary output" : "search exhausted";
    result.seconds = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - started).count();
    return result;
}

} // namespace fatag
