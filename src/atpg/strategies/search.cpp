#include "search.hpp"
#include "atpg/implication.hpp"

#include <algorithm>
#include <ctime>
#include <optional>

namespace fatag::detail {
namespace {
struct Choice { std::size_t pi; char preferred; };

std::optional<Choice> backtrace(const Circuit& circuit, const ImplicationState& state,
                               const std::string& cube, NetId net, char goal)
{
    for (std::size_t i = 0; i < circuit.primaryInputs.size(); ++i)
        if (circuit.primaryInputs[i] == net)
            return cube[i] == 'X' ? std::optional<Choice>{{i, goal}} : std::nullopt;
    const auto driver = circuit.nets[net].driver;
    if (!driver) return std::nullopt;
    const Gate& gate = circuit.gates[*driver];
    switch (gate.type) {
    case GateType::NOT: goal = goal == '0' ? '1' : '0'; break;
    case GateType::NAND:
    case GateType::NOR:
    case GateType::XNOR: goal = goal == '0' ? '1' : '0'; break;
    default: break;
    }
    char inputGoal = goal;
    if (gate.type == GateType::XOR || gate.type == GateType::XNOR) {
        bool parity = false;
        for (NetId input : gate.inputs)
            parity ^= state.nets[input].good == Ternary::One;
        inputGoal = (parity ^ (goal == '1')) ? '1' : '0';
    }
    // A controllable path must end at an unassigned PI. Repeated pins are
    // deliberately visited separately; the fallback search preserves completeness.
    for (NetId input : gate.inputs) {
        if (state.nets[input].good == Ternary::X) {
            auto choice = backtrace(circuit, state, cube, input, inputGoal);
            if (choice) return choice;
        }
    }
    return std::nullopt;
}

NetId siteNet(const Fault& fault)
{
    if (const auto* site = std::get_if<NetStem>(&fault.site)) return site->net;
    if (const auto* site = std::get_if<GateInputBranch>(&fault.site)) return site->net;
    return std::get<PrimaryOutputBranch>(fault.site).net;
}

std::optional<Choice> objective(const Circuit& circuit, const Fault& fault,
                                const ImplicationState& state, const std::string& cube)
{
    const NetId site = siteNet(fault);
    if (state.nets[site].good == Ternary::X)
        return backtrace(circuit, state, cube, site,
                         fault.value == StuckAt::Zero ? '1' : '0');
    for (GateId id : state.dFrontier) {
        const Gate& gate = circuit.gates[id];
        char noncontrolling = (gate.type == GateType::OR || gate.type == GateType::NOR)
                                  ? '0' : '1';
        if (gate.type == GateType::XOR || gate.type == GateType::XNOR)
            noncontrolling = '0';
        for (NetId input : gate.inputs) {
            if (state.nets[input].good != Ternary::X) continue;
            auto choice = backtrace(circuit, state, cube, input, noncontrolling);
            if (choice) return choice;
        }
    }
    return std::nullopt;
}

struct Search {
    const Circuit& circuit;
    const Fault& fault;
    const ATPGConfig& config;
    bool podem;
    FaultATPGResult result;
    std::string cube;
    bool aborted = false;

    bool expired() const
    {
        return (config.cpuDeadline && std::clock() >= config.cpuDeadline) ||
               (config.wallDeadline != std::chrono::steady_clock::time_point{} &&
                std::chrono::steady_clock::now() >= config.wallDeadline);
    }

    bool visit()
    {
        if (expired()) { aborted = true; result.reason = "total time limit"; return false; }
        const auto state = imply(circuit, fault, cube);
        if (state.detected) { result.cube.bits = cube; return true; }
        if (!state.potential) return false;
        std::optional<Choice> choice;
        if (podem) choice = objective(circuit, fault, state, cube);
        // A separate D-frontier-directed ordering, with exhaustive PI fallback.
        if (!podem && !state.dFrontier.empty()) {
            for (GateId id : state.dFrontier) {
                for (NetId input : circuit.gates[id].inputs) {
                    if (state.nets[input].good != Ternary::X) continue;
                    choice = backtrace(circuit, state, cube, input, '1');
                    if (choice) break;
                }
                if (choice) break;
            }
        }
        if (!choice) {
            for (std::size_t i = 0; i < cube.size(); ++i)
                if (cube[i] == 'X') { choice = Choice{i, '0'}; break; }
        }
        if (!choice) return false;
        const std::size_t index = choice->pi;
        const char first = choice->preferred;
        for (char value : {first, first == '0' ? '1' : '0'}) {
            if (result.backtracks >= config.backtrackLimit) {
                aborted = true; result.reason = "backtrack limit"; break;
            }
            cube[index] = value;
            ++result.decisions;
            if (visit()) return true;
            cube[index] = 'X';
            if (aborted) break;
            ++result.backtracks;
        }
        return false;
    }
};
} // namespace

FaultATPGResult searchFault(const Circuit& circuit, const Fault& fault,
                           const ATPGConfig& config, bool podem)
{
    const auto start = std::chrono::steady_clock::now();
    Search search{circuit, fault, config, podem, {}, std::string(circuit.primaryInputs.size(), 'X')};
    const bool found = search.visit();
    search.result.attempted = true;
    search.result.status = found ? FaultStatus::Detected :
                           search.aborted ? FaultStatus::Aborted : FaultStatus::Undetectable;
    if (search.result.reason.empty())
        search.result.reason = found ? "fault effect reached a primary output" : "search exhausted";
    search.result.seconds = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - start).count();
    return search.result;
}
} // namespace fatag::detail
