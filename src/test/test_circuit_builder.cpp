#include "circuit/circuit_builder.hpp"
#include "parser/parser.hpp"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using fatag::Circuit;
using fatag::CircuitBuilder;
using fatag::ErrorCode;
using fatag::Gate;
using fatag::GateType;
using fatag::NetId;

void require(bool condition, const std::string& message)
{
    if (!condition) {
        throw std::runtime_error(message);
    }
}

Circuit parseFile(const char* path)
{
    std::ifstream input(path, std::ios::binary);
    require(static_cast<bool>(input), "could not open " + std::string(path));
    return CircuitBuilder::build(fatag::parseNetlist(input));
}

void expectNames(const Circuit& circuit, const std::vector<NetId>& ids,
                 std::initializer_list<std::string_view> names, const std::string& label)
{
    require(ids.size() == names.size(), label + ": wrong number of nets");
    std::size_t index = 0;
    for (std::string_view name : names) {
        const std::string& actual = circuit.nets.at(ids[index++]).name;
        require(actual == name, label + ": expected net '" + std::string(name) +
                                "', got '" + actual + "'");
    }
}

void verifyGraph(const Circuit& circuit)
{
    require(circuit.nets.size() == circuit.primaryInputs.size() + circuit.gates.size(),
            "net count should equal inputs plus gates");
    require(circuit.topologicalOrder.size() == circuit.gates.size(),
            "topological order should contain every gate");

    for (NetId input : circuit.primaryInputs) {
        const auto& net = circuit.nets.at(input);
        require(!net.driver && net.level == 0, "primary input should have level zero");
    }
    for (NetId output : circuit.primaryOutputs) {
        require(circuit.nets.at(output).isPrimaryOutput, "primary output should have a PO tap");
    }

    std::vector<bool> seen(circuit.gates.size());
    std::size_t inputPins = 0;
    std::size_t depth = 0;
    for (fatag::GateId id : circuit.topologicalOrder) {
        const Gate& gate = circuit.gates.at(id);
        const auto& output = circuit.nets.at(gate.output);
        require(!seen[id], "topological order contains a duplicate gate");
        require(output.driver == id, "output net should point to its gate driver");

        std::size_t level = 0;
        for (NetId input : gate.inputs) {
            const auto& net = circuit.nets.at(input);
            require(!net.driver || seen.at(*net.driver), "gate appears before its driver");
            level = std::max(level, net.level + 1);
        }
        require(output.level == level, "incorrect level for " + output.name);
        depth = std::max(depth, level);
        inputPins += gate.inputs.size();
        seen[id] = true;
    }
    require(circuit.depth == depth, "incorrect circuit depth");

    std::size_t fanoutPins = 0;
    for (NetId id = 0; id < circuit.nets.size(); ++id) {
        for (const auto& sink : circuit.nets[id].fanout) {
            require(circuit.gates.at(sink.gate).inputs.at(sink.pin) == id,
                    "fanout should point to the input pin of the same net");
            ++fanoutPins;
        }
    }
    require(inputPins == fanoutPins, "each gate input pin must have a fanout connection");
}

void expectGate(const Circuit& circuit, const Gate& gate, std::string_view output, GateType type,
                std::initializer_list<std::string_view> inputs)
{
    require(circuit.nets.at(gate.output).name == output, "unexpected gate output");
    require(gate.type == type, "wrong gate type for " + std::string(output));
    expectNames(circuit, gate.inputs, inputs, "inputs of gate " + std::string(output));
}

void testC17(const char* path)
{
    const Circuit circuit = parseFile(path);
    expectNames(circuit, circuit.primaryInputs, {"1", "2", "3", "6", "7"}, "c17 inputs");
    expectNames(circuit, circuit.primaryOutputs, {"22", "23"}, "c17 outputs");
    require(circuit.nets.size() == 11 && circuit.gates.size() == 6 && circuit.depth == 3,
            "c17 should have 11 nets, 6 gates and depth 3");

    expectGate(circuit, circuit.gates[0], "10", GateType::NAND, {"1", "3"});
    expectGate(circuit, circuit.gates[1], "11", GateType::NAND, {"3", "6"});
    expectGate(circuit, circuit.gates[2], "16", GateType::NAND, {"2", "11"});
    expectGate(circuit, circuit.gates[3], "19", GateType::NAND, {"11", "7"});
    expectGate(circuit, circuit.gates[4], "22", GateType::NAND, {"10", "16"});
    expectGate(circuit, circuit.gates[5], "23", GateType::NAND, {"16", "19"});
    verifyGraph(circuit);
}

void testC432(const char* path)
{
    const Circuit circuit = parseFile(path);
    require(circuit.primaryInputs.size() == 36 && circuit.gates.size() == 160 &&
            circuit.nets.size() == 196, "c432 should have 36 inputs, 160 gates and 196 nets");
    expectNames(circuit, circuit.primaryOutputs, {"223", "329", "370", "421", "430", "431", "432"},
                "c432 outputs");
    expectGate(circuit, circuit.gates.front(), "118", GateType::NOT, {"1"});
    expectGate(circuit, circuit.gates.back(), "432", GateType::NAND, {"381", "422", "425", "429"});
    verifyGraph(circuit);
}

void testForwardReferences()
{
    std::istringstream input(
        "# Forward references and a repeated input pin\r\n"
        "OUTPUT(Last)\r\n"
        "OUTPUT(Feed)\r\n"
        "OUTPUT(a)\r\n"
        "Last = xNoR(Feed, Feed, A)\r\n"
        "Feed = buF(a)\r\n"
        "OUTPUT = BUFF(A) # A keyword can also spell a net name\r\n"
        "INPUT(a)\r\n"
        "input(A)\r\n"
        "output(OUTPUT)");
    const Circuit circuit = CircuitBuilder::build(fatag::parseNetlist(input));
    expectNames(circuit, circuit.primaryInputs, {"a", "A"}, "case-sensitive inputs");
    expectNames(circuit, circuit.primaryOutputs, {"Last", "Feed", "a", "OUTPUT"}, "forward outputs");
    require(circuit.primaryInputs == std::vector<NetId>{3, 4} &&
            circuit.primaryOutputs == std::vector<NetId>{0, 1, 3, 2},
            "net IDs should follow driver declaration order");
    require(circuit.topologicalOrder == std::vector<fatag::GateId>{1, 2, 0},
            "topological order should be deterministic for forward references");
    require(circuit.gates.size() == 3 && circuit.depth == 2, "forward circuit should have depth 2");
    expectGate(circuit, circuit.gates[0], "Last", GateType::XNOR, {"Feed", "Feed", "A"});
    expectGate(circuit, circuit.gates[1], "Feed", GateType::BUFF, {"a"});
    expectGate(circuit, circuit.gates[2], "OUTPUT", GateType::BUFF, {"A"});

    const auto& feed = circuit.nets.at(circuit.gates[1].output);
    require(feed.fanout.size() == 2 && feed.fanoutCount() == 3,
            "Feed should drive two input pins and its primary output");
    require(feed.fanout[0].gate == 0 && feed.fanout[0].pin == 0 &&
            feed.fanout[1].gate == 0 && feed.fanout[1].pin == 1,
            "repeated gate inputs should retain their separate pin indices");
    verifyGraph(circuit);
}

void testDirectPrimaryOutput()
{
    const fatag::ParsedNetlist netlist{
        {fatag::PrimaryOutputDeclaration{{"a", {1, 8}}, {1, 1}},
         fatag::PrimaryInputDeclaration{{"a", {2, 7}}, {2, 1}}},
        {2, 9}
    };
    const Circuit circuit = CircuitBuilder::build(netlist);
    require(circuit.gates.empty() && circuit.depth == 0, "PI-to-PO wiring needs no gates");
    require(circuit.primaryInputs == circuit.primaryOutputs && circuit.nets[0].fanoutCount() == 1,
            "a direct primary output should preserve its input net and tap");
    verifyGraph(circuit);
}

void testDeepNetlist()
{
    constexpr std::size_t gateCount = 2048;
    std::stringstream input;
    input << "INPUT(start)\nOUTPUT(n0)\n";
    for (std::size_t gate = 0; gate + 1 < gateCount; ++gate) {
        input << 'n' << gate << " = BUF(n" << gate + 1 << ")\n";
    }
    input << 'n' << gateCount - 1 << " = BUF(start)\n";

    const Circuit circuit = CircuitBuilder::build(fatag::parseNetlist(input));
    require(circuit.depth == gateCount, "deep circuit should levelize through all gates");
    verifyGraph(circuit);
}

struct ErrorCase {
    const char* label;
    const char* text;
    ErrorCode code;
    std::size_t line;
    std::size_t column;
};

void expectError(const ErrorCase& expected)
{
    std::istringstream input(expected.text);
    const auto netlist = fatag::parseNetlist(input);
    try {
        CircuitBuilder::build(netlist);
    } catch (const fatag::ParseError& error) {
        require(error.code == expected.code && error.line == expected.line &&
                error.column == expected.column, std::string(expected.label) + ": " + error.what());
        return;
    }
    throw std::runtime_error(std::string(expected.label) + ": expected a builder diagnostic");
}

void testDiagnostics()
{
    constexpr ErrorCase cases[] = {
        {"two gate drivers", "INPUT(a)\nOUTPUT(y)\ny = NOT(a)\ny = NOT(a)",
         ErrorCode::DuplicateDriver, 4, 1},
        {"input before gate driver", "INPUT(a)\nOUTPUT(a)\na = NOT(a)",
         ErrorCode::DuplicateDriver, 3, 1},
        {"gate before input driver", "a = NOT(b)\nINPUT(b)\nOUTPUT(a)\nINPUT(a)",
         ErrorCode::DuplicateDriver, 4, 7},
        {"case-sensitive undriven input", "INPUT(a)\nOUTPUT(y)\ny = NAND(a, A)",
         ErrorCode::UndrivenNet, 3, 13},
        {"missing output net", "INPUT(a)\nOUTPUT(y)", ErrorCode::MissingOutputNet, 2, 8},
        {"self loop", "INPUT(a)\nOUTPUT(y)\ny = AND(a, y)", ErrorCode::CombinationalLoop, 3, 1},
        {"cycle behind output", "INPUT(a)\nOUTPUT(y)\ny = NOT(b)\nb = NOT(c)\nc = AND(a, b)",
         ErrorCode::CombinationalLoop, 4, 1},
        {"duplicate INPUT", "INPUT(a)\nOUTPUT(a)\nINPUT(a)", ErrorCode::DuplicateDeclaration, 3, 7},
        {"duplicate OUTPUT", "INPUT(a)\nOUTPUT(a)\nOUTPUT(a)", ErrorCode::DuplicateDeclaration, 3, 8},
        {"no INPUT", "OUTPUT(y)\ny = NOT(a)\n", ErrorCode::MissingDeclaration, 3, 1},
        {"no OUTPUT", "INPUT(a)", ErrorCode::MissingDeclaration, 1, 9},
        {"empty file", "", ErrorCode::MissingDeclaration, 1, 1}
    };

    for (const ErrorCase& error : cases) {
        expectError(error);
    }
}

} // namespace

int main(int argc, char* argv[])
{
    if (argc != 3) {
        std::cerr << "Usage: test_circuit_builder <c17.bench> <c432.bench>\n";
        return 1;
    }

    try {
        testC17(argv[1]);
        testC432(argv[2]);
        testForwardReferences();
        testDirectPrimaryOutput();
        testDeepNetlist();
        testDiagnostics();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }

    std::cout << "Circuit builder tests passed for c17, c432, connectivity, levels and diagnostics.\n";
}
