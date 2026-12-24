#include "search.hpp"

#include "atpg/incremental_implication.hpp"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace fatag::detail {
namespace {

struct Choice {
    std::size_t pi;
    char preferred;
};

struct Objective {
    NetId net;
    Ternary value;
};

// Classic PODEM: a single objective, a single backtrace path to one primary
// input, and forward implication only. Decisions are always primary-input
// assignments, so no justification frontier is needed.
struct Solver {
    const Circuit& circuit;
    const Fault& fault;
    const ATPGConfig& config;
    IncrementalImplication implication;
    Controllability cost;
    FaultATPGResult result;
    std::string cube;
    std::vector<std::size_t> piIndex;
    std::vector<char> xpathMemo;
    Snapshot state;
    bool aborted = false;

    Solver(const Circuit& c, const Fault& f, const ATPGConfig& cfg)
        : circuit(c), fault(f), config(cfg), implication(c, f) {}

    void prepare()
    {
        implication.prepare();
        cost.compute(circuit);
        const std::size_t n = circuit.nets.size();
        piIndex.assign(n, n);
        xpathMemo.assign(n, 0);
        for (std::size_t i = 0; i < circuit.primaryInputs.size(); ++i)
            piIndex[circuit.primaryInputs[i]] = i;
    }

    bool expired() const
    {
        return (config.cpuDeadline && std::clock() >= config.cpuDeadline) ||
               (config.wallDeadline != std::chrono::steady_clock::time_point{} &&
                std::chrono::steady_clock::now() >= config.wallDeadline);
    }

    std::size_t controlCost(NetId net, Ternary value) const
    {
        return value == Ternary::Zero ? cost.zero[net] : cost.one[net];
    }

    // The objective is either to activate the fault or to hold a non-controlling
    // value on a side input of the D-frontier gate closest to an output.
    std::optional<Objective> objective() const
    {
        const NetId site = siteNet(fault);
        if (state[site].good == Ternary::X)
            return Objective{site, fault.value == StuckAt::Zero ? Ternary::One :
                                   Ternary::Zero};
        if (state.dFrontier.empty()) return std::nullopt;
        GateId selected = state.dFrontier.front();
        for (GateId id : state.dFrontier)
            if (cost.distanceToOutput[circuit.gates[id].output] <
                cost.distanceToOutput[circuit.gates[selected].output])
                selected = id;
        const Gate& gate = circuit.gates[selected];
        Ternary noncontrolling = Ternary::Zero;
        if (gate.type == GateType::AND || gate.type == GateType::NAND)
            noncontrolling = Ternary::One;
        for (NetId input : gate.inputs)
            if (state[input].good == Ternary::X)
                return Objective{input, noncontrolling};
        return std::nullopt;
    }

    // Walks one path back to an unassigned primary input, inverting the goal at
    // inverting gates. A goal needing every input picks the hardest of them so
    // that an impossible objective fails early; a goal needing one input picks
    // the easiest.
    std::optional<Choice> backtrace(NetId net, Ternary value) const
    {
        for (std::size_t step = 0; step <= circuit.nets.size(); ++step) {
            if (piIndex[net] != circuit.nets.size()) {
                if (cube[piIndex[net]] != 'X') return std::nullopt;
                return Choice{piIndex[net], value == Ternary::One ? '1' : '0'};
            }
            const auto driver = circuit.nets[net].driver;
            if (!driver) return std::nullopt;
            const Gate& gate = circuit.gates[*driver];
            if (gate.type == GateType::NOT) { net = gate.inputs[0]; value = invert(value); continue; }
            if (gate.type == GateType::BUFF) { net = gate.inputs[0]; continue; }
            if (gate.type == GateType::XOR || gate.type == GateType::XNOR) {
                bool parity = gate.type == GateType::XNOR;
                NetId chosen = circuit.nets.size();
                for (NetId input : oddInputs(gate)) {
                    const Ternary bit = state[input].good;
                    if (bit == Ternary::X) {
                        if (chosen == circuit.nets.size()) chosen = input;
                    } else {
                        parity ^= bit == Ternary::One;
                    }
                }
                if (chosen == circuit.nets.size()) return std::nullopt;
                // Remaining unknown inputs are assumed to settle at zero, so
                // this one carries the parity difference.
                net = chosen;
                value = (parity ^ (value == Ternary::One)) ? Ternary::One : Ternary::Zero;
                continue;
            }
            const bool inverting = gate.type == GateType::NAND || gate.type == GateType::NOR;
            if (inverting) value = invert(value);
            const bool andGate = gate.type == GateType::AND || gate.type == GateType::NAND;
            const Ternary controlling = andGate ? Ternary::Zero : Ternary::One;
            const bool needsOne = value == controlling;
            NetId chosen = circuit.nets.size();
            std::size_t best = needsOne ? std::numeric_limits<std::size_t>::max() : 0;
            for (NetId input : gate.inputs) {
                if (state[input].good != Ternary::X) continue;
                const std::size_t current = controlCost(input, value);
                if (chosen == circuit.nets.size() ||
                    (needsOne ? current < best : current > best)) {
                    chosen = input; best = current;
                }
            }
            if (chosen == circuit.nets.size()) return std::nullopt;
            net = chosen;
        }
        return std::nullopt;
    }

    std::optional<Choice> choose() const
    {
        if (const auto goal = objective()) {
            if (const auto choice = backtrace(goal->net, goal->value)) return choice;
        }
        // Falling back to an exhaustive primary-input split keeps an exhausted
        // search a sound redundancy proof when backtrace cannot pick a path.
        for (std::size_t i = 0; i < cube.size(); ++i)
            if (cube[i] == 'X') return Choice{i, '0'};
        return std::nullopt;
    }

    bool visit()
    {
        if (expired()) { aborted = true; result.reason = "total time limit"; return false; }
        implication.snapshot(state);
        if (state.detected) { result.cube.bits = cube; return true; }
        if (!state.potential) return false;
        if (state[siteNet(fault)].good != Ternary::X) {
            if (state.dFrontier.empty()) return false;
            if (!implication.anyFrontierObservable(state, xpathMemo)) return false;
        }
        const auto choice = choose();
        if (!choice) return false;
        for (char value : {choice->preferred, choice->preferred == '0' ? '1' : '0'}) {
            if (result.backtracks >= config.backtrackLimit) {
                aborted = true; result.reason = "backtrack limit"; return false;
            }
            const std::size_t checkpoint = implication.checkpoint();
            cube[choice->pi] = value;
            implication.assignPI(circuit.primaryInputs[choice->pi],
                                 value == '0' ? Ternary::Zero : Ternary::One);
            ++result.decisions;
            if (visit()) return true;
            implication.restore(checkpoint);
            cube[choice->pi] = 'X';
            if (aborted) return false;
            if (result.backtracks < config.backtrackLimit) ++result.backtracks;
        }
        return false;
    }
};

} // namespace

FaultATPGResult searchFault(const Circuit& circuit, const Fault& fault,
                            const ATPGConfig& config)
{
    const auto start = std::chrono::steady_clock::now();
    Solver solver(circuit, fault, config);
    solver.prepare();
    solver.cube.assign(circuit.primaryInputs.size(), 'X');
    const bool found = solver.visit();
    solver.result.attempted = true;
    solver.result.status = found ? FaultStatus::Detected :
                           solver.aborted ? FaultStatus::Aborted : FaultStatus::Undetectable;
    if (solver.result.reason.empty())
        solver.result.reason = found ? "fault effect reached a primary output" :
                                       "search exhausted";
    solver.result.seconds = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - start).count();
    return solver.result;
}

} // namespace fatag::detail
