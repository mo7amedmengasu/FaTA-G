#include "fan_strategy.hpp"

#include "domain/five_valued_logic.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <limits>
#include <optional>
#include <queue>
#include <string>
#include <utility>
#include <vector>

namespace fatag {
namespace {

struct Objective {
    NetId net;
    Ternary value;
    std::size_t weight;
};

struct Choice {
    std::size_t pi;
    char preferred;
};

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

struct Snapshot {
    const std::vector<LogicPair>& nets;
    bool detected = false;
    bool potential = false;
    std::vector<GateId> dFrontier;
};

// Forward values are kept in place. Each PI decision records only changed
// nets, and the event queue evaluates gates affected by those changes.
class IncrementalImplication {
public:
    IncrementalImplication(const Circuit& circuit, const Fault& fault)
        : circuit_(circuit), fault_(fault),
          stem_(std::get_if<NetStem>(&fault.site)),
          branch_(std::get_if<GateInputBranch>(&fault.site)),
          tap_(std::get_if<PrimaryOutputBranch>(&fault.site)),
          stuck_(fault.value == StuckAt::Zero ? Ternary::Zero : Ternary::One)
    {}

    void prepare()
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
            pending.push_back(siteNet(fault_));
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

    std::size_t checkpoint() const { return trail_.size(); }

    void assignPI(NetId net, Ternary bit)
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

    void restore(std::size_t checkpoint)
    {
        while (trail_.size() > checkpoint) {
            const auto entry = trail_.back();
            values_[entry.first] = entry.second;
            trail_.pop_back();
        }
    }

    Snapshot snapshot() const
    {
        Snapshot state{values_};
        for (NetId net : circuit_.primaryOutputs) {
            LogicPair value = values_[net];
            if (tap_ && tap_->net == net) value.faulty = stuck_;
            state.detected |= effect(value);
            state.potential |= value.good == Ternary::X || value.faulty == Ternary::X;
        }
        for (GateId id : reachableGates_) {
            const Gate& gate = circuit_.gates[id];
            const LogicPair output = values_[gate.output];
            if (output.good != Ternary::X && output.faulty != Ternary::X) continue;
            for (std::size_t pin = 0; pin < gate.inputs.size(); ++pin) {
                LogicPair input = values_[gate.inputs[pin]];
                if (branch_ && branch_->sink.gate == id && branch_->sink.pin == pin)
                    input.faulty = stuck_;
                if (effect(input)) { state.dFrontier.push_back(id); break; }
            }
        }
        return state;
    }

private:
    const Circuit& circuit_;
    const Fault& fault_;
    const NetStem* stem_;
    const GateInputBranch* branch_;
    const PrimaryOutputBranch* tap_;
    Ternary stuck_;
    std::vector<LogicPair> values_;
    std::vector<std::size_t> position_;
    std::vector<bool> queued_;
    std::vector<GateId> reachableGates_;
    std::vector<std::pair<NetId, LogicPair>> trail_;
    std::priority_queue<std::pair<std::size_t, GateId>,
        std::vector<std::pair<std::size_t, GateId>>,
        std::greater<std::pair<std::size_t, GateId>>> events_;

    void schedule(NetId net)
    {
        for (const InputPin& pin : circuit_.nets[net].fanout) {
            if (queued_[pin.gate]) continue;
            queued_[pin.gate] = true;
            events_.push({position_[pin.gate], pin.gate});
        }
    }

    Ternary evaluateSide(const Gate& gate, GateId id, bool faulty) const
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
            bool unknown = false;
            for (std::size_t pin = 0; pin < gate.inputs.size(); ++pin) {
                const Ternary bit = input(pin);
                if (bit == controlling) {
                    const bool inverted = gate.type == GateType::NAND || gate.type == GateType::NOR;
                    return inverted ? invert(controlling) : controlling;
                }
                unknown |= bit == Ternary::X;
            }
            if (unknown) return Ternary::X;
            const Ternary other = invert(controlling);
            return gate.type == GateType::NAND || gate.type == GateType::NOR ?
                invert(other) : other;
        }
        bool parity = gate.type == GateType::XNOR;
        for (std::size_t pin = 0; pin < gate.inputs.size(); ++pin) {
            const Ternary bit = input(pin);
            if (bit == Ternary::X) return Ternary::X;
            parity ^= bit == Ternary::One;
        }
        return parity ? Ternary::One : Ternary::Zero;
    }

    LogicPair evaluate(GateId id) const
    {
        const Gate& gate = circuit_.gates[id];
        LogicPair output{evaluateSide(gate, id, false), evaluateSide(gate, id, true)};
        if (stem_ && stem_->net == gate.output) output.faulty = stuck_;
        return output;
    }
};

struct Solver {
    const Circuit& circuit;
    const Fault& fault;
    const ATPGConfig& config;
    IncrementalImplication implication;
    FaultATPGResult result;
    std::string cube;
    std::vector<std::size_t> piIndex, cc0, cc1, dpo;
    std::vector<int> dominatorCache;
    bool aborted = false;

    Solver(const Circuit& c, const Fault& f, const ATPGConfig& cfg)
        : circuit(c), fault(f), config(cfg), implication(c, f) {}

    void prepare()
    {
        implication.prepare();
        const std::size_t n = circuit.nets.size();
        const std::size_t infinity = n + circuit.gates.size() + 1;
        piIndex.assign(n, n);
        cc0.assign(n, 1);
        cc1.assign(n, 1);
        dpo.assign(n, infinity);
        dominatorCache.assign(n, -2);
        for (std::size_t i = 0; i < circuit.primaryInputs.size(); ++i)
            piIndex[circuit.primaryInputs[i]] = i;
        for (NetId output : circuit.primaryOutputs) dpo[output] = 0;
        // FAN's testability ordering: easy values first, short output paths first.
        for (GateId id : circuit.topologicalOrder) {
            const Gate& gate = circuit.gates[id];
            std::size_t zero = 1, one = 1;
            if (gate.type == GateType::NOT) {
                zero += cc1[gate.inputs[0]]; one += cc0[gate.inputs[0]];
            } else if (gate.type == GateType::BUFF) {
                zero += cc0[gate.inputs[0]]; one += cc1[gate.inputs[0]];
            } else if (gate.type == GateType::AND || gate.type == GateType::NAND) {
                std::size_t low = infinity, high = 0;
                for (NetId input : gate.inputs) {
                    low = std::min(low, cc0[input]); high += cc1[input];
                }
                zero += gate.type == GateType::AND ? low : high;
                one += gate.type == GateType::AND ? high : low;
            } else if (gate.type == GateType::OR || gate.type == GateType::NOR) {
                std::size_t low = 0, high = infinity;
                for (NetId input : gate.inputs) {
                    low += cc0[input]; high = std::min(high, cc1[input]);
                }
                zero += gate.type == GateType::OR ? low : high;
                one += gate.type == GateType::OR ? high : low;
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
                dpo[input] = std::min(dpo[input], dpo[gate.output] + 1);
        }
    }

    bool expired() const
    {
        return (config.cpuDeadline && std::clock() >= config.cpuDeadline) ||
            (config.wallDeadline != std::chrono::steady_clock::time_point{} &&
             std::chrono::steady_clock::now() >= config.wallDeadline);
    }

    bool xPath(const Snapshot& state, NetId net, std::vector<char>& memo) const
    {
        if (memo[net]) return memo[net] == 2;
        memo[net] = 1;
        if (circuit.nets[net].isPrimaryOutput) { memo[net] = 2; return true; }
        for (const InputPin& pin : circuit.nets[net].fanout) {
            const NetId next = circuit.gates[pin.gate].output;
            const LogicPair value = state.nets[next];
            if (value.good != Ternary::X && value.faulty != Ternary::X &&
                !effect(value)) continue;
            if (xPath(state, next, memo)) { memo[net] = 2; return true; }
        }
        return false;
    }

    bool reaches(NetId source, NetId target) const
    {
        std::vector<char> seen(circuit.nets.size());
        std::vector<NetId> pending{source};
        for (std::size_t i = 0; i < pending.size(); ++i) {
            const NetId net = pending[i];
            if (net == target) return true;
            if (seen[net]) continue;
            seen[net] = 1;
            for (const InputPin& pin : circuit.nets[net].fanout)
                pending.push_back(circuit.gates[pin.gate].output);
        }
        return false;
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
                if (pin.gate != blocked)
                    pending.push_back(circuit.gates[pin.gate].output);
        }
        return false;
    }

    // A static dominator lies on every output path from this fanout stem.
    // Branch reachability masks locate reconvergence candidates; an output
    // bypass check rejects a common descendant that is not mandatory.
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
            const std::uint64_t mask = masks[output];
            if (!mask) continue;
            for (const InputPin& pin : circuit.nets[output].fanout)
                masks[circuit.gates[pin.gate].output] |= mask;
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

    void sensitize(const Snapshot& state, const Gate& gate,
                   std::vector<Objective>& goals, std::size_t weight,
                   std::optional<NetId> fromNet = std::nullopt) const
    {
        Ternary noncontrolling = Ternary::X;
        if (gate.type == GateType::AND || gate.type == GateType::NAND)
            noncontrolling = Ternary::One;
        if (gate.type == GateType::OR || gate.type == GateType::NOR)
            noncontrolling = Ternary::Zero;
        if (gate.type == GateType::XOR || gate.type == GateType::XNOR)
            noncontrolling = Ternary::Zero; // A parity preference, not a constraint.
        if (noncontrolling == Ternary::X) return;
        for (NetId input : gate.inputs)
            if (state.nets[input].good == Ternary::X &&
                (!fromNet || !reaches(*fromNet, input)))
                goals.push_back({input, noncontrolling, weight});
    }

    std::vector<Objective> objectives(const Snapshot& state)
    {
        const NetId site = siteNet(fault);
        if (state.nets[site].good == Ternary::X)
            return {{site, fault.value == StuckAt::Zero ? Ternary::One :
                           Ternary::Zero, 4}};
        std::vector<Objective> goals;
        if (state.dFrontier.empty()) return goals;
        std::vector<char> memo(circuit.nets.size());
        GateId selected = state.dFrontier.front();
        bool selectedOpen = xPath(state, circuit.gates[selected].output, memo);
        for (GateId id : state.dFrontier) {
            const bool open = xPath(state, circuit.gates[id].output, memo);
            if ((open && !selectedOpen) ||
                (open == selectedOpen && dpo[circuit.gates[id].output] <
                 dpo[circuit.gates[selected].output])) {
                selected = id; selectedOpen = open;
            }
        }
        const Gate& gate = circuit.gates[selected];
        sensitize(state, gate, goals, 3);
        if (state.dFrontier.size() != 1) return goals;
        // Unique-path sensitization from the chosen D-frontier gate. Once the
        // effect has only one onward gate, its side inputs are useful joint
        // objectives for multiple backtrace.
        NetId net = gate.output;
        while (!circuit.nets[net].isPrimaryOutput) {
            std::optional<GateId> nextId;
            const bool singleFanout = circuit.nets[net].fanout.size() == 1;
            if (singleFanout)
                nextId = circuit.nets[net].fanout[0].gate;
            else nextId = staticDominator(net);
            if (!nextId) break;
            const Gate& next = circuit.gates[*nextId];
            const LogicPair value = state.nets[next.output];
            if (value.good != Ternary::X && value.faulty != Ternary::X) break;
            sensitize(state, next, goals, 2,
                singleFanout ? std::nullopt : std::optional<NetId>(net));
            net = next.output;
        }
        return goals;
    }

    void backtrace(const Snapshot& state, NetId net, Ternary target,
                   std::size_t weight,
                   std::vector<std::pair<std::size_t, std::size_t>>& votes,
                   std::size_t depth = 0) const
    {
        if (depth > circuit.nets.size() || target == Ternary::X) return;
        const Ternary known = state.nets[net].good;
        if (known != Ternary::X) return;
        if (piIndex[net] != circuit.nets.size()) {
            auto& vote = votes[piIndex[net]];
            (target == Ternary::Zero ? vote.first : vote.second) += weight;
            return;
        }
        const auto driver = circuit.nets[net].driver;
        if (!driver) return;
        const Gate& gate = circuit.gates[*driver];
        if (circuit.nets[net].fanoutCount() > 1) ++weight;
        if (gate.type == GateType::NOT || gate.type == GateType::BUFF) {
            backtrace(state, gate.inputs[0], gate.type == GateType::NOT ?
                      invert(target) : target, weight, votes, depth + 1);
            return;
        }
        if (gate.type == GateType::NAND || gate.type == GateType::NOR ||
            gate.type == GateType::XNOR) target = invert(target);
        if (gate.type == GateType::AND || gate.type == GateType::NAND ||
            gate.type == GateType::OR || gate.type == GateType::NOR) {
            const bool andGate = gate.type == GateType::AND || gate.type == GateType::NAND;
            const Ternary controlling = andGate ? Ternary::Zero : Ternary::One;
            if (target != controlling) {
                for (NetId input : gate.inputs)
                    backtrace(state, input, invert(controlling), weight,
                              votes, depth + 1);
            } else {
                NetId easiest = circuit.nets.size();
                std::size_t cost = std::numeric_limits<std::size_t>::max();
                for (NetId input : gate.inputs) {
                    if (state.nets[input].good != Ternary::X) continue;
                    const std::size_t current = controlling == Ternary::Zero ?
                        cc0[input] : cc1[input];
                    if (current < cost) { cost = current; easiest = input; }
                }
                if (easiest != circuit.nets.size())
                    backtrace(state, easiest, controlling, weight, votes, depth + 1);
            }
            return;
        }
        // Parity-aware multiple backtrace: assign all but one unknown input
        // their easier values, then solve the last value from the parity.
        std::vector<NetId> unknown;
        bool parity = false;
        for (NetId input : oddInputs(gate)) {
            const Ternary value = state.nets[input].good;
            if (value == Ternary::X) unknown.push_back(input);
            else parity ^= value == Ternary::One;
        }
        for (std::size_t i = 0; i < unknown.size(); ++i) {
            const NetId input = unknown[i];
            Ternary value = cc0[input] <= cc1[input] ? Ternary::Zero : Ternary::One;
            if (i + 1 == unknown.size())
                value = (parity ^ (target == Ternary::One)) ?
                    Ternary::One : Ternary::Zero;
            else parity ^= value == Ternary::One;
            backtrace(state, input, value, weight, votes, depth + 1);
        }
    }

    std::optional<Choice> choose(const Snapshot& state)
    {
        std::vector<std::pair<std::size_t, std::size_t>> votes(cube.size());
        for (const Objective& goal : objectives(state))
            backtrace(state, goal.net, goal.value, goal.weight, votes);
        std::optional<Choice> best;
        std::size_t bestVotes = 0, bestBalance = 0;
        for (std::size_t i = 0; i < votes.size(); ++i) {
            if (cube[i] != 'X') continue;
            const auto [zero, one] = votes[i];
            const std::size_t total = zero + one;
            const std::size_t balance = std::max(zero, one) - std::min(zero, one);
            if (total > bestVotes || (total == bestVotes && balance > bestBalance)) {
                best = Choice{i, one >= zero ? '1' : '0'};
                bestVotes = total; bestBalance = balance;
            }
        }
        if (bestVotes) return best;
        // Search both values of every remaining PI when objectives cannot
        // choose one. This preserves a sound redundancy result on exhaustion.
        std::size_t nearest = circuit.nets.size();
        for (std::size_t i = 0; i < cube.size(); ++i) {
            if (cube[i] != 'X') continue;
            const NetId net = circuit.primaryInputs[i];
            if (!best || dpo[net] < nearest) {
                nearest = dpo[net];
                best = Choice{i, cc1[net] < cc0[net] ? '1' : '0'};
            }
        }
        return best;
    }

    bool visit()
    {
        if (expired()) { aborted = true; result.reason = "total time limit"; return false; }
        const Snapshot state = implication.snapshot();
        if (state.detected) { result.cube.bits = cube; return true; }
        if (!state.potential) return false;
        const auto choice = choose(state);
        if (!choice) return false;
        for (char value : {choice->preferred,
                           choice->preferred == '0' ? '1' : '0'}) {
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

FaultATPGResult FANStrategy::generate(const Circuit& circuit, const Fault& fault,
                                      const ATPGConfig& config) const
{
    const auto started = std::chrono::steady_clock::now();
    Solver solver(circuit, fault, config);
    solver.prepare();
    solver.cube.assign(circuit.primaryInputs.size(), 'X');
    const bool found = solver.visit();
    solver.result.attempted = true;
    solver.result.status = found ? FaultStatus::Detected :
        solver.aborted ? FaultStatus::Aborted : FaultStatus::Undetectable;
    if (solver.result.reason.empty()) solver.result.reason = found ?
        "fault effect reached a primary output" : "search exhausted";
    solver.result.seconds = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - started).count();
    return solver.result;
}

} // namespace fatag
