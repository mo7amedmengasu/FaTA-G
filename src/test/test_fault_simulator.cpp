#include "circuit/circuit_builder.hpp"
#include "fault/fault_generator.hpp"
#include "parser/parser.hpp"
#include "simulator/fault/fault_simulator.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <exception>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace {

using namespace fatag;

void require(bool condition, const std::string& message)
{
    if (!condition) throw std::runtime_error(message);
}

Circuit parse(const std::string& text)
{
    std::istringstream input(text);
    return CircuitBuilder::build(parseNetlist(input));
}

Circuit parseFile(const char* path)
{
    std::ifstream input(path);
    require(static_cast<bool>(input), "could not open benchmark " + std::string(path));
    return CircuitBuilder::build(parseNetlist(input));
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
        for (NetId net : gate.inputs) out << net << ',';
    }
    for (NetId net : circuit.primaryInputs) out << 'I' << net << ';';
    for (NetId net : circuit.primaryOutputs) out << 'O' << net << ';';
    for (GateId gate : circuit.topologicalOrder) out << 'T' << gate << ';';
    out << 'D' << circuit.depth;
    for (const Fault& fault : faults) {
        if (const auto* stem = std::get_if<NetStem>(&fault.site)) {
            out << "S" << stem->net;
        } else if (const auto* branch = std::get_if<GateInputBranch>(&fault.site)) {
            out << "B" << branch->net << ',' << branch->sink.gate << ',' << branch->sink.pin;
        } else {
            out << "P" << std::get<PrimaryOutputBranch>(fault.site).net;
        }
        out << static_cast<int>(fault.value) << ';';
    }
    return out.str();
}

bool detected(const SimulationResult& result, std::size_t pattern, std::size_t fault)
{
    const auto& row = result.detectedByPattern.at(pattern);
    return std::find(row.begin(), row.end(), fault) != row.end();
}

void verifyResult(const SimulationResult& result, std::size_t patterns, std::size_t faults)
{
    require(result.totalFaults == faults && result.detectedByPattern.size() == patterns,
            "result dimensions differ from inputs");
    require(result.detectedFaults.size() + result.undetectedFaults.size() == faults,
            "detected and undetected counts do not partition fault list");
    std::vector<bool> seen(faults);
    for (const auto& row : result.detectedByPattern) {
        require(std::is_sorted(row.begin(), row.end()) &&
                std::adjacent_find(row.begin(), row.end()) == row.end(),
                "detection row is not a set in fault-list order");
        for (std::size_t index : row) {
            require(index < faults, "detection index is out of range");
            seen[index] = true;
        }
    }
    for (std::size_t index : result.detectedFaults) {
        require(index < faults && seen[index], "unique detected list is incorrect");
        seen[index] = false;
    }
    require(std::none_of(seen.begin(), seen.end(), [](bool value) { return value; }),
            "detected list omitted a per-pattern detection");
    require(std::is_sorted(result.detectedFaults.begin(), result.detectedFaults.end()) &&
            std::is_sorted(result.undetectedFaults.begin(), result.undetectedFaults.end()),
            "aggregate fault lists are out of order");
    if (faults == 0) {
        require(!result.faultCoveragePercent, "coverage of an empty list must be N/A");
    } else {
        require(result.faultCoveragePercent &&
                std::abs(*result.faultCoveragePercent -
                    100.0 * result.detectedFaults.size() / faults) < 1e-10,
                "coverage percentage is incorrect");
    }
}

SimulationResult compareStrategies(const Circuit& circuit, const std::vector<Fault>& faults,
                                   const std::vector<TestPattern>& patterns,
                                   const std::string& label)
{
    const std::string before = snapshot(circuit, faults);
    const auto serial = FaultSimulator(SimulationMode::Serial).simulate(circuit, faults, patterns);
    verifyResult(serial, patterns.size(), faults.size());
    for (SimulationMode mode : {SimulationMode::PPSF, SimulationMode::SPPF}) {
        const auto actual = FaultSimulator(mode).simulate(circuit, faults, patterns);
        verifyResult(actual, patterns.size(), faults.size());
        if (actual.detectedByPattern != serial.detectedByPattern ||
            actual.detectedFaults != serial.detectedFaults ||
            actual.undetectedFaults != serial.undetectedFaults ||
            actual.faultCoveragePercent != serial.faultCoveragePercent) {
            for (std::size_t pattern = 0; pattern < patterns.size(); ++pattern) {
                if (actual.detectedByPattern[pattern] != serial.detectedByPattern[pattern]) {
                    throw std::runtime_error(label + ": strategy differs on pattern " +
                        std::to_string(pattern) + " (" + patterns[pattern].bits + ")");
                }
            }
            throw std::runtime_error(label + ": aggregate strategy result differs");
        }
    }
    require(snapshot(circuit, faults) == before, label + ": simulation changed its inputs");
    return serial;
}

std::vector<TestPattern> patternsFor(std::size_t width, std::size_t count, unsigned seed)
{
    std::vector<TestPattern> patterns;
    patterns.reserve(count);
    std::minstd_rand random(seed);
    for (std::size_t index = 0; index < count; ++index) {
        TestPattern pattern{std::string(width, '0')};
        if (index == 1) {
            pattern.bits.assign(width, '1');
        } else if (index == 2) {
            for (std::size_t bit = 1; bit < width; bit += 2) pattern.bits[bit] = '1';
        } else if (index == 3) {
            for (std::size_t bit = 0; bit < width; bit += 2) pattern.bits[bit] = '1';
        } else if (index > 3) {
            for (char& bit : pattern.bits) bit = random() & 1U ? '1' : '0';
        }
        patterns.push_back(std::move(pattern));
    }
    return patterns;
}

std::size_t findStem(const Circuit& circuit, const std::vector<Fault>& faults,
                     const std::string& name, StuckAt stuck)
{
    for (std::size_t index = 0; index < faults.size(); ++index) {
        if (const auto* stem = std::get_if<NetStem>(&faults[index].site)) {
            if (circuit.nets[stem->net].name == name && faults[index].value == stuck) return index;
        }
    }
    throw std::runtime_error("missing stem fault on " + name);
}

void testLabAnd()
{
    const auto circuit = parse("INPUT(A)\nINPUT(B)\nOUTPUT(Y)\nY = AND(A,B)\n");
    const auto faults = FaultGenerator::generate(circuit);
    const std::vector<TestPattern> patterns{{"00"}, {"01"}, {"10"}, {"11"}};
    const auto result = compareStrategies(circuit, faults, patterns, "lab AND");
    const auto sa0 = findStem(circuit, faults, "Y", StuckAt::Zero);
    const auto sa1 = findStem(circuit, faults, "Y", StuckAt::One);
    require(!detected(result, 0, sa0) && !detected(result, 1, sa0) &&
            !detected(result, 2, sa0) && detected(result, 3, sa0),
            "Y-SA0 should be detected only by 11");
    require(detected(result, 0, sa1) && detected(result, 1, sa1) &&
            detected(result, 2, sa1) && !detected(result, 3, sa1),
            "Y-SA1 should be detected by 00, 01 and 10");

    const auto unknown = compareStrategies(circuit, faults,
                                           {{"X0"}, {"X1"}, {"1x"}}, "lab AND with X");
    require(detected(unknown, 0, sa1) && !detected(unknown, 1, sa0) &&
            !detected(unknown, 2, sa0),
            "unknown outputs must not be counted as known fault detections");
}

void testGateTypesAndUnknowns()
{
    for (const char* gate : {"AND", "OR", "NOT", "NAND", "NOR", "XOR", "XNOR", "BUFF"}) {
        const bool unary = std::string(gate) == "NOT" || std::string(gate) == "BUFF";
        const Circuit circuit = parse(std::string("INPUT(a)\n") +
            (unary ? "" : "INPUT(b)\nINPUT(c)\n") +
            "OUTPUT(y)\ny = " + gate + (unary ? "(a)\n" : "(a,b,c)\n"));
        const auto faults = FaultGenerator::generate(circuit);
        std::vector<TestPattern> patterns;
        const std::size_t count = unary ? 3 : 27;
        for (std::size_t number = 0; number < count; ++number) {
            std::size_t digits = number;
            TestPattern pattern{std::string(circuit.primaryInputs.size(), '0')};
            for (char& bit : pattern.bits) {
                bit = "01X"[digits % 3];
                digits /= 3;
            }
            patterns.push_back(std::move(pattern));
        }
        compareStrategies(circuit, faults, patterns, gate);
    }
}

void testSitesAndPropagation()
{
    const Circuit circuit = parse("INPUT(A)\nINPUT(B)\nOUTPUT(A)\nOUTPUT(Y)\n"
                                  "X = AND(A,B)\nY = OR(X,B)\n");
    const auto faults = FaultGenerator::generate(circuit);
    const std::vector<TestPattern> patterns{{"10"}, {"11"}, {"00"}, {"X0"}, {"1X"}};
    const auto result = compareStrategies(circuit, faults, patterns, "stem, branch and PO tap");
    const auto stem = findStem(circuit, faults, "A", StuckAt::Zero);
    std::size_t branch = faults.size(), tap = faults.size();
    for (std::size_t index = 0; index < faults.size(); ++index) {
        if (faults[index].value != StuckAt::Zero) continue;
        if (const auto* site = std::get_if<GateInputBranch>(&faults[index].site)) {
            if (circuit.nets[site->net].name == "A") branch = index;
        } else if (const auto* site = std::get_if<PrimaryOutputBranch>(&faults[index].site)) {
            if (circuit.nets[site->net].name == "A") tap = index;
        }
    }
    require(branch < faults.size() && tap < faults.size(), "missing branch or output tap");
    require(detected(result, 0, stem) && !detected(result, 0, branch) &&
            detected(result, 0, tap), "A stem and PO tap must differ from its masked branch");
    require(!detected(result, 1, branch),
            "OR with B=1 must mask the AND branch fault");

    const Circuit propagating = parse("INPUT(A)\nINPUT(B)\nOUTPUT(A)\nOUTPUT(Y)\n"
                                      "Y = AND(A,B)\n");
    const auto propagationFaults = FaultGenerator::generate(propagating);
    const auto propagated = compareStrategies(propagating, propagationFaults,
                                              {{"10"}, {"11"}}, "branch propagation");
    std::size_t propagationBranch = propagationFaults.size();
    for (std::size_t index = 0; index < propagationFaults.size(); ++index) {
        if (const auto* site = std::get_if<GateInputBranch>(&propagationFaults[index].site)) {
            if (propagating.nets[site->net].name == "A" &&
                propagationFaults[index].value == StuckAt::Zero) {
                propagationBranch = index;
            }
        }
    }
    require(propagationBranch < propagationFaults.size() &&
            !detected(propagated, 0, propagationBranch) &&
            detected(propagated, 1, propagationBranch),
            "A branch must propagate through AND when B=1");

    const Circuit repeated = parse("INPUT(A)\nOUTPUT(Y)\nY = AND(A,A)\n");
    compareStrategies(repeated, FaultGenerator::generate(repeated),
                      {{"0"}, {"1"}, {"X"}}, "repeated input pins");

    const Circuit reconvergent = parse("INPUT(A)\nINPUT(B)\nOUTPUT(Y)\nOUTPUT(Z)\n"
                                      "N = NOT(A)\nM = AND(A,B)\n"
                                      "Y = XOR(N,M)\nZ = NOR(N,M)\n");
    compareStrategies(reconvergent, FaultGenerator::generate(reconvergent),
                      {{"00"}, {"01"}, {"10"}, {"11"}, {"X0"}, {"1X"}, {"XX"}},
                      "reconvergent fanout and multiple outputs");
}

void testEmptyAndInvalid()
{
    const auto circuit = parse("INPUT(A)\nOUTPUT(A)\n");
    const auto faults = FaultGenerator::generate(circuit);
    const auto emptyFaults = compareStrategies(circuit, {}, {{"0"}, {"1"}}, "empty faults");
    require(!emptyFaults.faultCoveragePercent && emptyFaults.detectedByPattern.size() == 2,
            "empty fault list should have N/A coverage");
    const auto noPatterns = compareStrategies(circuit, faults, {}, "empty patterns");
    require(noPatterns.undetectedFaults.size() == faults.size() &&
            noPatterns.faultCoveragePercent == 0.0, "no patterns should detect no faults");
    compareStrategies(Circuit{}, {}, {{""}}, "empty circuit");

    for (SimulationMode mode : {SimulationMode::Serial, SimulationMode::PPSF,
                                SimulationMode::SPPF}) {
        for (const TestPattern& invalid : {TestPattern{""}, TestPattern{"00"},
                                           TestPattern{"?"}}) {
            try {
                FaultSimulator(mode).simulate(circuit, faults, {invalid});
            } catch (const std::invalid_argument&) {
                continue;
            }
            throw std::runtime_error("accepted invalid pattern");
        }
        try {
            FaultSimulator(mode).simulate(circuit,
                {{GateInputBranch{0, {0, 0}}, StuckAt::Zero}}, {{"0"}});
        } catch (const std::invalid_argument&) {
            continue;
        }
        throw std::runtime_error("accepted invalid fault site");
    }
}

void testBatchBoundaries(const Circuit& c17, const Circuit& c432)
{
    const auto c17Faults = FaultGenerator::generate(c17);
    const std::size_t patternCounts[] = {63, 64, 65, 127, 128, 129};
    for (std::size_t count : patternCounts) {
        compareStrategies(c17, c17Faults, patternsFor(5, count, 19),
                          "pattern batch boundary " + std::to_string(count));
    }
    const auto allFaults = FaultGenerator::generate(c432);
    const std::size_t faultCounts[] = {62, 63, 64, 125, 126, 127};
    for (std::size_t count : faultCounts) {
        const std::vector<Fault> subset(allFaults.begin(), allFaults.begin() + count);
        compareStrategies(c432, subset, {TestPattern{std::string(36, '0')},
                                         TestPattern{std::string(36, '1')}},
                          "fault batch boundary " + std::to_string(count));
    }
}

void testBenchmarks(int argc, char* argv[])
{
    bool sawC17 = false, sawC432 = false;
    Circuit c17, c432;
    for (int argument = 1; argument < argc; ++argument) {
        const Circuit circuit = parseFile(argv[argument]);
        const auto allFaults = FaultGenerator::generate(circuit);
        const std::string path = argv[argument];
        const std::size_t slash = path.find_last_of("/\\");
        const std::string name = path.substr(slash == std::string::npos ? 0 : slash + 1);
        if (name == "c17.bench") {
            sawC17 = true;
            c17 = circuit;
            std::vector<TestPattern> patterns;
            for (unsigned value = 0; value < 32; ++value) {
                TestPattern pattern{"00000"};
                for (std::size_t bit = 0; bit < 5; ++bit) {
                    pattern.bits[bit] = (value & (1U << (4 - bit))) ? '1' : '0';
                }
                patterns.push_back(std::move(pattern));
            }
            compareStrategies(circuit, allFaults, patterns, name);
            require(allFaults.size() == 34, "c17 fault count differs from specification");
        } else {
            if (name == "c432.bench") {
                sawC432 = true;
                c432 = circuit;
            }
            std::vector<Fault> sampled;
            if (name == "c432.bench") {
                sampled = allFaults;
            } else {
                const std::size_t front = std::min<std::size_t>(64, allFaults.size());
                sampled.insert(sampled.end(), allFaults.begin(), allFaults.begin() + front);
                if (allFaults.size() > front) {
                    const std::size_t back = std::min<std::size_t>(64, allFaults.size() - front);
                    sampled.insert(sampled.end(), allFaults.end() - back, allFaults.end());
                }
            }
            compareStrategies(circuit, sampled,
                              patternsFor(circuit.primaryInputs.size(), 8, 1), name);
        }
        std::cout << name << ": simulator strategies agree\n";
    }
    require(sawC17 && sawC432, "c17 and c432 benchmarks are required");
    testBatchBoundaries(c17, c432);
}

} // namespace

int main(int argc, char* argv[])
{
    if (argc < 2) {
        std::cerr << "Usage: test_fault_simulator <benchmark.bench> ...\n";
        return 1;
    }
    try {
        testLabAnd();
        testGateTypesAndUnknowns();
        testSitesAndPropagation();
        testEmptyAndInvalid();
        testBenchmarks(argc, argv);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
