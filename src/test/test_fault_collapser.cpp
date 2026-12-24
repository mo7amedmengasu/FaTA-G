#include "circuit/circuit_builder.hpp"
#include "fault/fault_collapser.hpp"
#include "fault/fault_generator.hpp"
#include "parser/parser.hpp"

#include <algorithm>
#include <cstdint>
#include <exception>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace fatag;

void require(bool condition, const std::string& message)
{
    if (!condition) {
        throw std::runtime_error(message);
    }
}

Circuit parse(const std::string& bench)
{
    std::istringstream input(bench);
    return CircuitBuilder::build(parseNetlist(input));
}

Circuit parseFile(const char* path)
{
    std::ifstream input(path);
    require(static_cast<bool>(input), "could not open " + std::string(path));
    return CircuitBuilder::build(parseNetlist(input));
}

std::string faultKey(const Fault& fault)
{
    std::string key;
    if (const auto* stem = std::get_if<NetStem>(&fault.site)) {
        key = "S:" + std::to_string(stem->net);
    } else if (const auto* branch = std::get_if<GateInputBranch>(&fault.site)) {
        key = "B:" + std::to_string(branch->net) + ':' +
              std::to_string(branch->sink.gate) + ':' + std::to_string(branch->sink.pin);
    } else {
        key = "P:" + std::to_string(std::get<PrimaryOutputBranch>(fault.site).net);
    }
    return key + (fault.value == StuckAt::Zero ? ":0" : ":1");
}

std::size_t faultIndex(const std::vector<Fault>& faults, const std::string& key)
{
    for (std::size_t index = 0; index < faults.size(); ++index) {
        if (faultKey(faults[index]) == key) {
            return index;
        }
    }
    throw std::runtime_error("missing fault " + key);
}

// Independent binary evaluator: a branch changes only its gate input pin, a
// stem changes the net for every sink, and a PO tap changes only the output.
std::vector<bool> evaluate(const Circuit& circuit, std::uint64_t pattern,
                           const Fault* fault = nullptr)
{
    std::vector<bool> nets(circuit.nets.size());
    const auto stuck = [fault]() { return fault->value == StuckAt::One; };
    for (std::size_t bit = 0; bit < circuit.primaryInputs.size(); ++bit) {
        const NetId net = circuit.primaryInputs[bit];
        bool value = (pattern >> bit) & 1U;
        if (fault && std::holds_alternative<NetStem>(fault->site) &&
            std::get<NetStem>(fault->site).net == net) {
            value = stuck();
        }
        nets[net] = value;
    }

    for (GateId id : circuit.topologicalOrder) {
        const Gate& gate = circuit.gates[id];
        std::vector<bool> inputs;
        inputs.reserve(gate.inputs.size());
        for (std::size_t pin = 0; pin < gate.inputs.size(); ++pin) {
            bool value = nets[gate.inputs[pin]];
            if (fault) {
                if (const auto* branch = std::get_if<GateInputBranch>(&fault->site)) {
                    if (branch->sink.gate == id && branch->sink.pin == pin) {
                        value = stuck();
                    }
                }
            }
            inputs.push_back(value);
        }

        bool value = false;
        switch (gate.type) {
        case GateType::AND:
        case GateType::NAND:
            value = std::all_of(inputs.begin(), inputs.end(), [](bool input) { return input; });
            if (gate.type == GateType::NAND) value = !value;
            break;
        case GateType::OR:
        case GateType::NOR:
            value = std::any_of(inputs.begin(), inputs.end(), [](bool input) { return input; });
            if (gate.type == GateType::NOR) value = !value;
            break;
        case GateType::XOR:
        case GateType::XNOR:
            for (bool input : inputs) value ^= input;
            if (gate.type == GateType::XNOR) value = !value;
            break;
        case GateType::NOT: value = !inputs[0]; break;
        case GateType::BUFF: value = inputs[0]; break;
        }
        if (fault) {
            if (const auto* stem = std::get_if<NetStem>(&fault->site)) {
                if (stem->net == gate.output) value = stuck();
            }
        }
        nets[gate.output] = value;
    }

    std::vector<bool> outputs;
    for (NetId net : circuit.primaryOutputs) {
        bool value = nets[net];
        if (fault) {
            if (const auto* tap = std::get_if<PrimaryOutputBranch>(&fault->site)) {
                if (tap->net == net) value = stuck();
            }
        }
        outputs.push_back(value);
    }
    return outputs;
}

std::vector<std::uint64_t> detectingSets(const Circuit& circuit,
                                         const std::vector<Fault>& faults)
{
    require(circuit.primaryInputs.size() <= 5, "exhaustive helper is for small circuits");
    std::vector<std::uint64_t> sets(faults.size());
    const std::uint64_t patterns = std::uint64_t{1} << circuit.primaryInputs.size();
    for (std::uint64_t pattern = 0; pattern < patterns; ++pattern) {
        const auto good = evaluate(circuit, pattern);
        for (std::size_t index = 0; index < faults.size(); ++index) {
            if (evaluate(circuit, pattern, &faults[index]) != good) {
                sets[index] |= std::uint64_t{1} << pattern;
            }
        }
    }
    return sets;
}

void verifyResult(const std::vector<Fault>& faults, const CollapseResult& result)
{
    const std::size_t count = faults.size();
    require(result.retainedIndices.size() == result.retainedFaults.size(), "retained sizes differ");
    require(result.retainedIndices.size() + result.removed.size() == count,
            "some original faults disappeared");
    require(result.equivalenceRepresentative.size() == count && result.retainedFor.size() == count,
            "per-fault traceability has wrong size");
    require(std::is_sorted(result.retainedIndices.begin(), result.retainedIndices.end()),
            "retained faults are out of original order");
    std::set<std::size_t> retained(result.retainedIndices.begin(), result.retainedIndices.end());
    std::set<std::string> uniqueFaults;
    require(retained.size() == result.retainedIndices.size(), "duplicate retained index");
    for (std::size_t position = 0; position < result.retainedIndices.size(); ++position) {
        const std::size_t index = result.retainedIndices[position];
        require(index < count && faultKey(result.retainedFaults[position]) == faultKey(faults[index]),
                "retained fault differs from original");
        require(uniqueFaults.insert(faultKey(result.retainedFaults[position])).second,
                "duplicate retained fault");
    }
    for (std::size_t index = 0; index < count; ++index) {
        require(result.equivalenceRepresentative[index] < count &&
                retained.count(result.retainedFor[index]) == 1,
                "invalid original-to-retained mapping");
    }
    for (const RemovedFault& removed : result.removed) {
        require(removed.originalIndex < count && !retained.count(removed.originalIndex) &&
                removed.equivalenceRepresentativeIndex ==
                    result.equivalenceRepresentative[removed.originalIndex] &&
                removed.retainedIndex == result.retainedFor[removed.originalIndex],
                "invalid removal relationship");
        const bool equivalent = removed.equivalenceRepresentativeIndex != removed.originalIndex;
        const bool dominated = removed.retainedIndex != removed.equivalenceRepresentativeIndex;
        require(removed.reason == (equivalent && dominated
                    ? RemovalReason::EquivalentAndDominated
                    : (equivalent ? RemovalReason::Equivalent : RemovalReason::Dominated)),
                "incorrect removal reason");
    }
}

void verifyExhaustive(const Circuit& circuit, const std::vector<Fault>& faults,
                      const CollapseResult& result)
{
    const auto sets = detectingSets(circuit, faults);
    for (std::size_t index = 0; index < faults.size(); ++index) {
        require(sets[index] == sets[result.equivalenceRepresentative[index]],
                "equivalence class has different detecting patterns");
        require((sets[result.retainedFor[index]] & ~sets[index]) == 0,
                "retained fault does not imply detection of removed fault");
    }
    for (const auto& edge : result.dominanceImplications) {
        require((sets[edge.harderIndex] & ~sets[edge.easierIndex]) == 0,
                "dominance direction is incorrect");
    }
}

std::string snapshot(const Circuit& circuit, const std::vector<Fault>& faults)
{
    std::ostringstream out;
    for (const Net& net : circuit.nets) {
        out << net.name << ':' << (net.driver ? std::to_string(*net.driver) : "PI")
            << ':' << net.isPrimaryOutput << ':' << net.level << ';';
        for (const auto& pin : net.fanout) out << pin.gate << ',' << pin.pin << ';';
    }
    for (const Gate& gate : circuit.gates) {
        out << static_cast<int>(gate.type) << ':' << gate.output << ':' << gate.line
            << ':' << gate.column << ';';
        for (NetId input : gate.inputs) out << input << ',';
    }
    for (NetId id : circuit.primaryInputs) out << "I" << id << ';';
    for (NetId id : circuit.primaryOutputs) out << "O" << id << ';';
    for (GateId id : circuit.topologicalOrder) out << "T" << id << ';';
    out << "D" << circuit.depth;
    for (const Fault& fault : faults) out << faultKey(fault) << ';';
    return out.str();
}

CollapseResult check(const Circuit& circuit, const std::vector<Fault>& faults,
                     CollapseMode mode, bool exhaustive = true)
{
    const std::string before = snapshot(circuit, faults);
    const auto result = FaultCollapser::collapse(circuit, faults, mode);
    require(snapshot(circuit, faults) == before, "collapser modified its inputs");
    verifyResult(faults, result);
    if (exhaustive) verifyExhaustive(circuit, faults, result);

    const auto again = FaultCollapser::collapse(circuit, faults, mode);
    require(result.retainedIndices == again.retainedIndices &&
            result.equivalenceRepresentative == again.equivalenceRepresentative &&
            result.retainedFor == again.retainedFor,
            "collapsing is not deterministic");
    return result;
}

void testSimpleGates()
{
    struct Case { const char* gate; bool unary; std::size_t equivalent; std::size_t dominated;
                  std::size_t both; };
    const Case cases[] = {
        {"AND", false, 4, 5, 3}, {"NAND", false, 4, 5, 3},
        {"OR", false, 4, 5, 3}, {"NOR", false, 4, 5, 3},
        {"NOT", true, 2, 4, 2}, {"BUFF", true, 2, 4, 2},
        {"XOR", false, 6, 6, 6}, {"XNOR", false, 6, 6, 6}
    };
    for (const auto& item : cases) {
        const Circuit circuit = parse(std::string("INPUT(a)\n") +
            (item.unary ? "" : "INPUT(b)\n") + "OUTPUT(y)\ny = " + item.gate +
            (item.unary ? "(a)\n" : "(a,b)\n"));
        const auto faults = FaultGenerator::generate(circuit);
        const auto equivalent = check(circuit, faults, CollapseMode::Equivalence);
        require(equivalent.retainedIndices.size() == item.equivalent,
                std::string(item.gate) + " equivalence count");
        if (!item.unary && item.equivalent == 4) {
            const StuckAt controlling = (std::string(item.gate) == "AND" ||
                                         std::string(item.gate) == "NAND")
                                            ? StuckAt::Zero : StuckAt::One;
            const auto outputFault = faultIndex(faults, std::string("S:2:") +
                ((std::string(item.gate) == "AND" || std::string(item.gate) == "NOR")
                    ? "0" : "1"));
            const auto firstInput = faultIndex(faults, std::string("S:0:") +
                (controlling == StuckAt::Zero ? "0" : "1"));
            require(equivalent.equivalenceRepresentative[outputFault] == firstInput,
                    std::string(item.gate) + " should retain the first input pin");
        }
        require(check(circuit, faults, CollapseMode::Dominance).retainedIndices.size() ==
                item.dominated, std::string(item.gate) + " dominance count");
        require(check(circuit, faults, CollapseMode::Both).retainedIndices.size() == item.both,
                std::string(item.gate) + " combined count");
    }
}

void testTransitiveAndFanout()
{
    const Circuit buffers = parse("INPUT(a)\nOUTPUT(y)\nx = BUFF(a)\ny = BUFF(x)\n");
    const auto bufferFaults = FaultGenerator::generate(buffers);
    const auto equivalent = check(buffers, bufferFaults, CollapseMode::Equivalence);
    require(equivalent.retainedIndices.size() == 2 &&
            equivalent.retainedFor[faultIndex(bufferFaults, "S:2:0")] ==
                faultIndex(bufferFaults, "S:0:0"),
            "buffer chain should keep the upstream input representative");

    const Circuit andChain = parse("INPUT(a)\nINPUT(b)\nINPUT(c)\nOUTPUT(y)\n"
                                   "x = AND(a,b)\ny = AND(x,c)\n");
    const auto chainFaults = FaultGenerator::generate(andChain);
    const auto dominant = check(andChain, chainFaults, CollapseMode::Dominance);
    require(dominant.retainedFor[faultIndex(chainFaults, "S:4:1")] ==
                faultIndex(chainFaults, "S:0:1"),
            "transitive AND dominance should reach the final output fault");

    const Circuit fanout = parse("INPUT(a)\nINPUT(b)\nOUTPUT(a)\nOUTPUT(y)\n"
                                 "x = AND(a,a)\ny = OR(x,b)\n");
    const auto fanoutFaults = FaultGenerator::generate(fanout);
    const auto result = check(fanout, fanoutFaults, CollapseMode::Both);
    const auto branch0 = faultIndex(fanoutFaults, "B:0:0:0:0");
    const auto branch1 = faultIndex(fanoutFaults, "B:0:0:1:0");
    const auto stem = faultIndex(fanoutFaults, "S:0:0");
    const auto tap = faultIndex(fanoutFaults, "P:0:0");
    require(result.equivalenceRepresentative[branch0] ==
            result.equivalenceRepresentative[branch1],
            "separate repeated pins should follow the same local equivalence");
    require(result.equivalenceRepresentative[branch0] == branch0,
            "the first repeated input pin should be the representative");
    require(result.equivalenceRepresentative[stem] !=
            result.equivalenceRepresentative[branch0] &&
            result.equivalenceRepresentative[tap] !=
            result.equivalenceRepresentative[branch0] &&
            result.retainedFor[tap] == tap,
            "fanout stem and PO tap must stay separate from gate input branches");
}

void testBenchmark(const char* path, const std::string& name,
                   std::size_t expectedOriginal, bool exhaustive)
{
    const Circuit circuit = parseFile(path);
    const auto faults = FaultGenerator::generate(circuit);
    if (expectedOriginal != 0) {
        require(faults.size() == expectedOriginal, name + " original count");
    }
    const auto equivalent = check(circuit, faults, CollapseMode::Equivalence, exhaustive);
    const auto dominant = check(circuit, faults, CollapseMode::Dominance, exhaustive);
    const auto both = check(circuit, faults, CollapseMode::Both, exhaustive);
    require(both.retainedIndices.size() <= equivalent.retainedIndices.size() &&
            both.retainedIndices.size() <= dominant.retainedIndices.size(),
            name + " combined mode retained too many faults");
    if (name == "c17") {
        require(equivalent.retainedIndices.size() == 22, "c17 must collapse to 22 faults");
        std::size_t sa0 = 0;
        for (const auto& fault : equivalent.retainedFaults) sa0 += fault.value == StuckAt::Zero;
        require(sa0 == 11, "c17 collapsed SA0/SA1 split must be 11/11");
    }
    if (name == "c432") {
        const auto count = equivalent.retainedIndices.size();
        require(count >= 514 && count <= 534, "c432 equivalence count outside 2% reference");
    }
    std::cout << name << ": original " << faults.size()
              << ", equivalence " << equivalent.retainedIndices.size()
              << ", dominance " << dominant.retainedIndices.size()
              << ", both " << both.retainedIndices.size() << '\n';
}

} // namespace

int main(int argc, char* argv[])
{
    if (argc < 2) {
        std::cerr << "Usage: test_fault_collapser <benchmark.bench> ...\n";
        return 1;
    }
    try {
        for (CollapseMode mode : {CollapseMode::Equivalence, CollapseMode::Dominance,
                                  CollapseMode::Both}) {
            check(Circuit{}, {}, mode);
        }
        testSimpleGates();
        testTransitiveAndFanout();
        const Circuit nonempty = parse("INPUT(a)\nOUTPUT(a)\n");
        for (CollapseMode mode : {CollapseMode::Equivalence, CollapseMode::Dominance,
                                  CollapseMode::Both}) {
            check(nonempty, {}, mode);
        }
        for (int index = 1; index < argc; ++index) {
            const std::string path = argv[index];
            const std::size_t start = path.find_last_of("/\\");
            const std::string filename = path.substr(start == std::string::npos ? 0 : start + 1);
            const std::size_t dot = filename.rfind(".bench");
            const std::string name = dot == std::string::npos ? filename : filename.substr(0, dot);
            testBenchmark(argv[index], name, name == "c17" ? 34 : (name == "c432" ? 864 : 0),
                          name == "c17");
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
