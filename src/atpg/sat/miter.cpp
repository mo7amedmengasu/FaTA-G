#include "miter.hpp"

#include "solver.hpp"

#include <stdexcept>
#include <vector>

namespace fatag::sat {
namespace {

// Tseitin clauses relating a gate output literal to its input literals. Every
// clause direction is emitted, so the encoding is equivalence, not implication.
void encodeGate(Solver& solver, GateType type, Lit output, const std::vector<Lit>& inputs)
{
    auto both = [&](Lit a, Lit b) {
        solver.addClause({negate(a), b});
        solver.addClause({a, negate(b)});
    };
    switch (type) {
    case GateType::BUFF: both(output, inputs.at(0)); return;
    case GateType::NOT: both(output, negate(inputs.at(0))); return;
    case GateType::AND:
    case GateType::NAND: {
        // out (or its negation for NAND) is the conjunction of the inputs.
        const Lit conjunction = type == GateType::AND ? output : negate(output);
        std::vector<Lit> wide{conjunction};
        for (Lit input : inputs) {
            solver.addClause({negate(conjunction), input});
            wide.push_back(negate(input));
        }
        solver.addClause(std::move(wide));
        return;
    }
    case GateType::OR:
    case GateType::NOR: {
        const Lit disjunction = type == GateType::OR ? output : negate(output);
        std::vector<Lit> wide{negate(disjunction)};
        for (Lit input : inputs) {
            solver.addClause({disjunction, negate(input)});
            wide.push_back(input);
        }
        solver.addClause(std::move(wide));
        return;
    }
    case GateType::XOR:
    case GateType::XNOR: {
        // Chained two-input parity; auxiliary variables hold the prefixes.
        Lit running = inputs.at(0);
        for (std::size_t i = 1; i < inputs.size(); ++i) {
            const bool last = i + 1 == inputs.size();
            const Lit result = last
                ? (type == GateType::XOR ? output : negate(output))
                : makeLit(solver.newVariable(), false);
            const Lit a = running, b = inputs[i];
            solver.addClause({negate(result), a, b});
            solver.addClause({negate(result), negate(a), negate(b)});
            solver.addClause({result, negate(a), b});
            solver.addClause({result, a, negate(b)});
            running = result;
        }
        if (inputs.size() == 1)
            both(output, type == GateType::XOR ? inputs[0] : negate(inputs[0]));
        return;
    }
    }
    throw std::logic_error("unsupported gate type in miter encoding");
}

} // namespace

MiterResult solveMiter(const Circuit& circuit, const Fault& fault,
                       std::size_t conflictBudget)
{
    MiterResult result;
    const auto* stem = std::get_if<NetStem>(&fault.site);
    const auto* branch = std::get_if<GateInputBranch>(&fault.site);
    const auto* tap = std::get_if<PrimaryOutputBranch>(&fault.site);
    const bool stuckOne = fault.value == StuckAt::One;

    Solver solver;
    const int alwaysTrue = solver.newVariable();
    solver.addClause({makeLit(alwaysTrue, false)});
    const Lit constantStuck = makeLit(alwaysTrue, !stuckOne);

    std::vector<int> good(circuit.nets.size());
    for (NetId net = 0; net < circuit.nets.size(); ++net) good[net] = solver.newVariable();
    auto goodLit = [&](NetId net) { return makeLit(good[net], false); };

    std::vector<Lit> inputs;
    for (GateId id : circuit.topologicalOrder) {
        const Gate& gate = circuit.gates[id];
        inputs.clear();
        for (NetId net : gate.inputs) inputs.push_back(goodLit(net));
        encodeGate(solver, gate.type, goodLit(gate.output), inputs);
    }

    // A primary-output tap carries the stuck value only to that one output, so
    // no faulty cone exists: the fault is testable exactly when the good value
    // on that net can be the opposite of the stuck value.
    if (tap) {
        solver.addClause({makeLit(good[tap->net], stuckOne)});
        const Outcome outcome = solver.solve(conflictBudget);
        result.conflicts = solver.conflicts();
        if (outcome == Outcome::Budget) return result;
        if (outcome == Outcome::Unsatisfiable) { result.verdict = Verdict::Redundant; return result; }
        result.verdict = Verdict::Testable;
        for (NetId pi : circuit.primaryInputs)
            result.cube += solver.value(good[pi]) ? '1' : '0';
        return result;
    }

    const NetId origin = stem ? stem->net : circuit.gates[branch->sink.gate].output;
    std::vector<char> cone(circuit.nets.size(), 0);
    std::vector<NetId> pending{origin};
    cone[origin] = 1;
    for (std::size_t i = 0; i < pending.size(); ++i)
        for (const InputPin& pin : circuit.nets[pending[i]].fanout) {
            const NetId next = circuit.gates[pin.gate].output;
            if (cone[next]) continue;
            cone[next] = 1;
            pending.push_back(next);
        }

    std::vector<int> faulty(circuit.nets.size(), -1);
    for (NetId net = 0; net < circuit.nets.size(); ++net)
        if (cone[net]) faulty[net] = solver.newVariable();
    auto faultyLit = [&](NetId net) {
        return cone[net] ? makeLit(faulty[net], false) : goodLit(net);
    };

    for (GateId id : circuit.topologicalOrder) {
        const Gate& gate = circuit.gates[id];
        if (!cone[gate.output]) continue;
        if (stem && gate.output == stem->net) continue; // Driven by the stuck value.
        inputs.clear();
        for (std::size_t pin = 0; pin < gate.inputs.size(); ++pin) {
            const bool faultedPin = branch && branch->sink.gate == id && branch->sink.pin == pin;
            inputs.push_back(faultedPin ? constantStuck : faultyLit(gate.inputs[pin]));
        }
        encodeGate(solver, gate.type, faultyLit(gate.output), inputs);
    }
    if (stem) solver.addClause({makeLit(faulty[stem->net], !stuckOne)});

    // Require a difference at some primary output inside the cone.
    std::vector<Lit> anyDifference;
    for (NetId output : circuit.primaryOutputs) {
        if (!cone[output]) continue;
        const Lit differs = makeLit(solver.newVariable(), false);
        const Lit g = goodLit(output), f = faultyLit(output);
        solver.addClause({negate(differs), g, f});
        solver.addClause({negate(differs), negate(g), negate(f)});
        anyDifference.push_back(differs);
    }
    if (anyDifference.empty()) { result.verdict = Verdict::Redundant; return result; }
    solver.addClause(std::move(anyDifference));

    const Outcome outcome = solver.solve(conflictBudget);
    result.conflicts = solver.conflicts();
    if (outcome == Outcome::Budget) return result;
    if (outcome == Outcome::Unsatisfiable) { result.verdict = Verdict::Redundant; return result; }
    result.verdict = Verdict::Testable;
    for (NetId pi : circuit.primaryInputs)
        result.cube += solver.value(good[pi]) ? '1' : '0';
    return result;
}

} // namespace fatag::sat
