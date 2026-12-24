#include "atpg/atpg_engine.hpp"
#include "atpg/implication.hpp"
#include "atpg/strategies/d_algorithm_strategy.hpp"
#include "atpg/strategies/fan_strategy.hpp"
#include "atpg/strategies/podem_strategy.hpp"
#include "circuit/circuit_builder.hpp"
#include "domain/five_valued_logic.hpp"
#include "fault/fault_generator.hpp"
#include "parser/parser.hpp"
#include <fstream>
#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <sstream>
#include <random>
namespace {
void check(bool condition, const char* message)
{ if (!condition) throw std::runtime_error(message); }
fatag::Circuit parse(const std::string& text)
{ std::istringstream in(text); return fatag::CircuitBuilder::build(fatag::parseNetlist(in)); }
void logic()
{
    using namespace fatag;
    check(evaluateGate(GateType::AND, std::vector<FiveValue>{FiveValue::D, FiveValue::One}) ==
          FiveValue::D, "D propagation through AND");
    check(evaluateGate(GateType::NAND, std::vector<FiveValue>{FiveValue::D, FiveValue::One}) ==
          FiveValue::DBar, "D inversion through NAND");
    check(evaluateGate(GateType::XOR, std::vector<FiveValue>{FiveValue::D, FiveValue::One,
          FiveValue::One}) == FiveValue::D, "multi-input XOR parity");
    check(evaluateGate(GateType::XNOR, std::vector<FiveValue>{FiveValue::D, FiveValue::One,
          FiveValue::One}) == FiveValue::DBar, "multi-input XNOR parity");
    check(!compatible(pairOf(FiveValue::D), pairOf(FiveValue::DBar)), "D conflict");
    check(intersect(LogicPair{Ternary::One, Ternary::X},
                    LogicPair{Ternary::X, Ternary::Zero}) ==
          std::optional<LogicPair>({Ternary::One, Ternary::Zero}), "partial intersection");
}
void oracle(const fatag::Circuit& circuit)
{
    using namespace fatag;
    check(circuit.primaryInputs.size() <= 10, "oracle circuit too large");
    const auto faults = FaultGenerator::generate(circuit);
    std::vector<TestPattern> all;
    for (std::size_t n = 0; n < (std::size_t{1} << circuit.primaryInputs.size()); ++n) {
        TestPattern p{std::string(circuit.primaryInputs.size(), '0')};
        for (std::size_t bit = 0; bit < p.bits.size(); ++bit)
            if (n & (std::size_t{1} << bit)) p.bits[bit] = '1';
        all.push_back(p);
    }
    FaultSimulator simulator(SimulationMode::Serial);
    const auto exhaustive = simulator.simulate(circuit, faults, all);
    for (std::size_t f = 0; f < faults.size(); ++f) {
        const bool detectable = std::find(exhaustive.detectedFaults.begin(),
            exhaustive.detectedFaults.end(), f) != exhaustive.detectedFaults.end();
        for (ATPGAlgorithm algorithm : {ATPGAlgorithm::PODEM,
                                        ATPGAlgorithm::DAlgorithm, ATPGAlgorithm::FAN}) {
            ATPGConfig config; config.backtrackLimit = 1000000;
            PODEMStrategy podem; DAlgorithmStrategy d; FANStrategy fan;
            const auto result = algorithm == ATPGAlgorithm::PODEM ?
                podem.generate(circuit, faults[f], config) :
                algorithm == ATPGAlgorithm::FAN ?
                fan.generate(circuit, faults[f], config) :
                d.generate(circuit, faults[f], config);
            if (result.status != (detectable ? FaultStatus::Detected : FaultStatus::Undetectable)) {
                std::cerr << "fault " << f << " algorithm " <<
                    (algorithm == ATPGAlgorithm::DAlgorithm ? "D" :
                     algorithm == ATPGAlgorithm::FAN ? "FAN" : "PODEM") <<
                    " expected detectable " << detectable << " got status " <<
                    static_cast<int>(result.status) << "\n";
                throw std::runtime_error("ATPG classification disagrees with exhaustive oracle");
            }
            if (detectable) {
                TestPattern binary = result.cube;
                for (char& bit : binary.bits) if (bit == 'X') bit = '0';
                check(!simulator.simulate(circuit, {faults[f]}, {binary}).detectedFaults.empty(),
                      "ATPG cube failed independent fault simulation");
            }
        }
    }
}
}
int main(int argc, char* argv[])
{
    try {
        if (argc != 2) throw std::runtime_error("usage: test_atpg c17.bench");
        logic();
        oracle(parse("INPUT(a)\nINPUT(b)\nOUTPUT(z)\nz = XOR(a,a,b)\n"));
        oracle(parse("INPUT(a)\nINPUT(b)\nOUTPUT(z)\nn = AND(a,b)\nz = OR(n,a)\n"));
        oracle(parse("INPUT(a)\nINPUT(b)\nINPUT(c)\nOUTPUT(z)\n"
                     "n = XOR(a,b,c)\nz = XNOR(n,a,c)\n"));
        oracle(parse("INPUT(a)\nINPUT(b)\nINPUT(c)\nINPUT(d)\nOUTPUT(z)\n"
                     "z = XNOR(a,a,b,c,d)\n"));
        oracle(parse("INPUT(a)\nINPUT(b)\nOUTPUT(z)\nOUTPUT(a)\n"
                     "n = NOT(a)\nz = BUFF(n)\n"));
        oracle(parse("INPUT(a)\nINPUT(b)\nINPUT(c)\nOUTPUT(z)\n"
                     "n = NAND(a,b)\nm = NOR(a,c)\nz = OR(n,m)\n"));
        std::minstd_rand random(7);
        const char* gateTypes[] = {"AND", "OR", "NAND", "NOR", "XOR", "XNOR",
                                   "NOT", "BUFF"};
        for (int trial = 0; trial < 24; ++trial) {
            std::ostringstream source;
            source << "INPUT(a)\nINPUT(b)\nINPUT(c)\nOUTPUT(n3)\n";
            if (trial % 3 == 0) source << "OUTPUT(a)\n";
            std::vector<std::string> nets = {"a", "b", "c"};
            for (int gate = 1; gate <= 3; ++gate) {
                const int type = random() % 8;
                source << 'n' << gate << " = " << gateTypes[type] << '(';
                source << nets[random() % nets.size()];
                if (type < 6) source << ',' << nets[random() % nets.size()];
                source << ")\n";
                nets.push_back("n" + std::to_string(gate));
            }
            oracle(parse(source.str()));
        }
        std::ifstream in(argv[1]);
        if (!in) throw std::runtime_error("cannot read c17");
        const auto c17 = fatag::CircuitBuilder::build(fatag::parseNetlist(in));
        check(c17.primaryInputs.size() == 5, "c17 input count");
        oracle(c17);
        fatag::ATPGConfig stopped;
        stopped.backtrackLimit = 0;
        const auto c17Faults = fatag::FaultGenerator::generate(c17);
        check(fatag::DAlgorithmStrategy().generate(c17, c17Faults.front(), stopped).status ==
              fatag::FaultStatus::Aborted, "D-algorithm must report an exhausted budget as aborted");
        check(fatag::FANStrategy().generate(c17, c17Faults.front(), stopped).status ==
              fatag::FaultStatus::Aborted, "FAN must report an exhausted budget as aborted");
        std::cout << "ATPG algorithms agree with exhaustive oracle on small circuits and c17\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n'; return 1;
    }
}
