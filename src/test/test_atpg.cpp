#include "atpg/atpg_engine.hpp"
#include "atpg/implication.hpp"
#include "atpg/strategies/d_algorithm_strategy.hpp"
#include "atpg/strategies/fan_strategy.hpp"
#include "atpg/strategies/podem_strategy.hpp"
#include "atpg/strategies/sat_strategy.hpp"
#include "circuit/circuit_builder.hpp"
#include "diagnostics/errors.hpp"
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
std::string g_source_fwd;
fatag::Circuit parse(const std::string& text);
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
std::string g_source;
fatag::Circuit parse(const std::string& text)
{ g_source = text; std::istringstream in(text); return fatag::CircuitBuilder::build(fatag::parseNetlist(in)); }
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
        for (ATPGAlgorithm algorithm : {ATPGAlgorithm::PODEM, ATPGAlgorithm::DAlgorithm,
                                        ATPGAlgorithm::FAN, ATPGAlgorithm::SAT}) {
            ATPGConfig config; config.backtrackLimit = 1000000;
            PODEMStrategy podem; DAlgorithmStrategy d; FANStrategy fan; SATStrategy sat;
            const auto result = algorithm == ATPGAlgorithm::PODEM ?
                podem.generate(circuit, faults[f], config) :
                algorithm == ATPGAlgorithm::FAN ?
                fan.generate(circuit, faults[f], config) :
                algorithm == ATPGAlgorithm::SAT ?
                sat.generate(circuit, faults[f], config) :
                d.generate(circuit, faults[f], config);
            if (result.status != (detectable ? FaultStatus::Detected : FaultStatus::Undetectable)) {
                std::cerr << "fault " << f << " algorithm " <<
                    (algorithm == ATPGAlgorithm::DAlgorithm ? "D" :
                     algorithm == ATPGAlgorithm::FAN ? "FAN" :
                     algorithm == ATPGAlgorithm::SAT ? "SAT" : "PODEM") <<
                    " expected detectable " << detectable << " got status " <<
                    static_cast<int>(result.status) << "\n";
                std::cerr << "--- circuit ---\n" << g_source << "---------------\n";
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
        // Fanout-free, so FAN's structural pass classifies every internal line
        // as free. The free line h nevertheless lies in the output cone of s,
        // and must carry the fault effect: deciding a single value on it rules
        // out both D and D-bar and turns a testable fault into a false
        // redundancy. See the free/head note in fan/engine.hpp.
        oracle(parse("INPUT(s)\nINPUT(b)\nINPUT(c)\nOUTPUT(z)\n"
                     "h = XOR(s,b)\nz = AND(h,c)\n"));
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
        // Wider, deeper circuits with reconvergent fanout and several outputs.
        // The D-frontier and X-path cutoffs only fire on structures like these,
        // so a redundancy they prove must still agree with exhaustive search.
        for (int trial = 0; trial < 120; ++trial) {
            const std::size_t inputs = 4 + random() % 3;   // 4..6 primary inputs
            const std::size_t gateCount = 5 + random() % 6; // 5..10 gates
            std::ostringstream source;
            std::vector<std::string> nets;
            for (std::size_t i = 0; i < inputs; ++i) {
                nets.push_back(std::string(1, char('a' + i)));
                source << "INPUT(" << nets.back() << ")\n";
            }
            std::ostringstream body;
            for (std::size_t gate = 1; gate <= gateCount; ++gate) {
                const int type = random() % 8;
                const std::string name = "n" + std::to_string(gate);
                body << name << " = " << gateTypes[type] << '(';
                body << nets[random() % nets.size()];
                if (type < 6) {
                    const std::size_t extra = 1 + random() % 2; // fan-in 2 or 3
                    for (std::size_t i = 0; i < extra; ++i)
                        body << ',' << nets[random() % nets.size()];
                }
                body << ")\n";
                nets.push_back(name);
            }
            // Declare the last gate plus a couple of earlier nets as outputs.
            source << "OUTPUT(n" << gateCount << ")\n";
            for (std::size_t extra = 0; extra < 2; ++extra) {
                const std::size_t pick = 1 + random() % gateCount;
                if (pick != gateCount) source << "OUTPUT(n" << pick << ")\n";
            }
            const std::string whole = source.str() + body.str();
            std::istringstream text(whole);
            g_source = whole;
            try {
                oracle(fatag::CircuitBuilder::build(fatag::parseNetlist(text)));
            } catch (const fatag::ParseError&) {
                continue; // A duplicate OUTPUT draw; the next trial covers it.
            }
        }
        // Fanout-free circuits specifically. The sweeps above draw inputs at
        // random from every earlier net, so they almost always produce fanout
        // and leave most lines bound; a bug in how free and head lines interact
        // with the fault cone hides there. Here every net is consumed exactly
        // once, so the whole circuit is one tree and nothing is bound at all.
        std::minstd_rand treeRandom(20261227);
        const char* treeGates[] = {"AND", "OR", "NAND", "NOR", "XOR", "XNOR"};
        for (int trial = 0; trial < 200; ++trial) {
            const std::size_t inputs = 3 + treeRandom() % 4; // 3..6 primary inputs
            std::ostringstream source;
            std::vector<std::string> pool;
            for (std::size_t i = 0; i < inputs; ++i) {
                pool.push_back(std::string(1, char('a' + i)));
                source << "INPUT(" << pool.back() << ")\n";
            }
            std::ostringstream body;
            std::size_t gate = 0;
            while (pool.size() > 1) {
                const std::size_t fanin = std::min<std::size_t>(2 + treeRandom() % 2, pool.size());
                const std::string name = "n" + std::to_string(++gate);
                body << name << " = " << treeGates[treeRandom() % 6] << '(';
                for (std::size_t i = 0; i < fanin; ++i) {
                    // Draw without replacement: a net consumed here can never be
                    // consumed again, which is what keeps the circuit fanout-free.
                    const std::size_t pick = treeRandom() % pool.size();
                    body << (i ? "," : "") << pool[pick];
                    pool.erase(pool.begin() + static_cast<std::ptrdiff_t>(pick));
                }
                body << ")\n";
                pool.push_back(name);
            }
            source << "OUTPUT(" << pool.front() << ")\n";
            const std::string whole = source.str() + body.str();
            std::istringstream text(whole);
            g_source = whole;
            oracle(fatag::CircuitBuilder::build(fatag::parseNetlist(text)));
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
