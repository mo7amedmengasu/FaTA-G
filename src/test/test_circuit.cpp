#include "circuit/circuit_builder.hpp"

#include <cstddef>
#include <exception>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using fatag::LogicCircuit;
using fatag::LogicValue;

void expectOutput(const LogicCircuit& circuit, std::string_view inputs, std::string_view expected)
{
    const std::string actual = circuit.evaluate(inputs);
    if (actual != expected) {
        throw std::runtime_error("for inputs " + std::string(inputs) + ", expected " +
                                 std::string(expected) + ", got " + actual);
    }
}

void testGateTypes()
{
    std::istringstream input(
        "INPUT(a)\nINPUT(b)\nINPUT(c)\n"
        "OUTPUT(and_out)\nOUTPUT(or_out)\nOUTPUT(not_out)\n"
        "OUTPUT(nand_out)\nOUTPUT(nor_out)\nOUTPUT(xor_out)\nOUTPUT(xnor_out)\n"
        "OUTPUT(buff_out)\nOUTPUT(buf_out)\nOUTPUT(a)\n"
        "and_out = AND(a,b,c)\nor_out = OR(a,b,c)\nnot_out = NOT(a)\n"
        "nand_out = NAND(a,b,c)\nnor_out = NOR(a,b,c)\nxor_out = XOR(a,b,c)\n"
        "xnor_out = XNOR(a,b,c)\nbuff_out = BUFF(b)\nbuf_out = BUF(c)\n");
    const auto circuit = fatag::buildCircuit(fatag::parseNetlist(input));
    expectOutput(circuit, "000", "0011101000");
    expectOutput(circuit, "111", "1100010111");
    expectOutput(circuit, "110", "0101001101");
    expectOutput(circuit, "100", "0101010001");
    expectOutput(circuit, "0x0", "0X11XXXX00");
    expectOutput(circuit, "1X1", "X10X0XXX11");
    expectOutput(circuit, "xxx", "XXXXXXXXXX");
}

void testC17(const char* path)
{
    std::ifstream input(path);
    if (!input) {
        throw std::runtime_error("could not open c17 fixture");
    }
    const auto circuit = fatag::buildCircuit(fatag::parseNetlist(input));

    // Use the six c17 NAND equations as an independent binary reference.
    for (unsigned pattern = 0; pattern < 32; ++pattern) {
        std::string bits(5, '0');
        for (std::size_t index = 0; index < bits.size(); ++index) {
            if (pattern & (1U << (bits.size() - index - 1))) {
                bits[index] = '1';
            }
        }
        const bool net10 = !(bits[0] == '1' && bits[2] == '1');
        const bool net11 = !(bits[2] == '1' && bits[3] == '1');
        const bool net16 = !(bits[1] == '1' && net11);
        const bool net19 = !(net11 && bits[4] == '1');
        const std::string expected{net10 && net16 ? '0' : '1', net16 && net19 ? '0' : '1'};
        expectOutput(circuit, bits, expected);
    }
    expectOutput(circuit, "0000X", "0X");

    const std::vector<LogicValue> values{
        LogicValue::One, LogicValue::Zero, LogicValue::One, LogicValue::Zero, LogicValue::Zero
    };
    const auto nets = circuit.evaluateNets(values);
    const auto& graph = circuit.graph();
    if (nets.size() != graph.nets.size() || nets[graph.gates.front().output] != LogicValue::Zero ||
        nets[graph.primaryOutputs.front()] != LogicValue::One) {
        throw std::runtime_error("incorrect net-indexed values for c17 input 10100");
    }

    for (std::string_view invalid : {"101", "100?0"}) {
        try {
            circuit.evaluate(invalid);
        } catch (const std::invalid_argument&) {
            continue;
        }
        throw std::runtime_error("accepted invalid vector " + std::string(invalid));
    }
}

void testInvalidGateOrder()
{
    std::istringstream input("INPUT(a)\nOUTPUT(y)\ny = NOT(b)\nb = BUF(a)\n");
    auto parsed = fatag::parseNetlist(input);
    std::swap(parsed.topologicalOrder.front(), parsed.topologicalOrder.back());
    try {
        fatag::buildCircuit(std::move(parsed));
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("builder accepted a gate before its driver");
}

} // namespace

int main(int argc, char* argv[])
{
    if (argc != 2) {
        std::cerr << "Usage: test_circuit <c17.bench>\n";
        return 1;
    }

    try {
        testGateTypes();
        testC17(argv[1]);
        testInvalidGateOrder();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
