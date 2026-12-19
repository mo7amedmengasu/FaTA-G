#include "circuit/circuit_builder.hpp"
#include "parser/parser.hpp"
#include "simulator/logic_simulator.hpp"

#include <cstddef>
#include <algorithm>
#include <exception>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using fatag::Circuit;
using fatag::CircuitBuilder;
using fatag::LogicSimulator;
using fatag::LogicValue;

void expectOutput(const Circuit& circuit, std::string_view inputs, std::string_view expected)
{
    const std::string actual = LogicSimulator::evaluate(circuit, inputs);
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
    const auto circuit = CircuitBuilder::build(fatag::parseNetlist(input));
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
    const auto circuit = CircuitBuilder::build(fatag::parseNetlist(input));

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
    const auto nets = LogicSimulator::evaluateNets(circuit, values);
    if (nets.size() != circuit.nets.size() ||
        nets[circuit.gates.front().output] != LogicValue::Zero ||
        nets[circuit.primaryOutputs.front()] != LogicValue::One) {
        throw std::runtime_error("incorrect net-indexed values for c17 input 10100");
    }

    for (std::string_view invalid : {"101", "100?0"}) {
        try {
            LogicSimulator::evaluate(circuit, invalid);
        } catch (const std::invalid_argument&) {
            continue;
        }
        throw std::runtime_error("accepted invalid vector " + std::string(invalid));
    }
}

void testC432(const char* path)
{
    std::ifstream input(path);
    if (!input) {
        throw std::runtime_error("could not open c432 fixture");
    }
    const auto circuit = CircuitBuilder::build(fatag::parseNetlist(input));
    expectOutput(circuit, std::string(36, '0'), "0000000");
    expectOutput(circuit, std::string(36, '1'), "0000111");
    expectOutput(circuit, std::string(36, 'X'), "XXXXXXX");
}

const std::string& benchmarkNamed(const std::vector<std::string>& paths, std::string_view name)
{
    const auto found = std::find_if(paths.begin(), paths.end(), [name](const std::string& path) {
        const std::size_t start = path.find_last_of("/\\");
        return std::string_view(path).substr(start == std::string::npos ? 0 : start + 1) == name;
    });
    if (found == paths.end()) {
        throw std::runtime_error("missing benchmark " + std::string(name));
    }
    return *found;
}

void testReference(const char* oraclePath, const std::vector<std::string>& paths)
{
    std::ifstream oracle(oraclePath);
    if (!oracle) {
        throw std::runtime_error("could not open CircuitGraph oracle " + std::string(oraclePath));
    }

    for (const std::string& path : paths) {
        std::ifstream input(path, std::ios::binary);
        if (!input) {
            throw std::runtime_error("could not open benchmark " + path);
        }
        const auto circuit = CircuitBuilder::build(fatag::parseNetlist(input));

        std::string header;
        if (!std::getline(oracle, header)) {
            throw std::runtime_error("missing CircuitGraph results for " + path);
        }
        const std::size_t tab = header.find('\t');
        if (tab == std::string::npos || header.substr(0, tab) != path) {
            throw std::runtime_error("CircuitGraph benchmark order differs at " + path);
        }
        const std::size_t count = std::stoull(header.substr(tab + 1));
        if (count == 0) {
            throw std::runtime_error("no CircuitGraph vectors for " + path);
        }

        for (std::size_t index = 0; index < count; ++index) {
            std::string row;
            if (!std::getline(oracle, row)) {
                throw std::runtime_error("missing CircuitGraph vector for " + path);
            }
            const std::size_t separator = row.find('\t');
            if (separator == std::string::npos) {
                throw std::runtime_error("malformed CircuitGraph result for " + path);
            }
            const std::string vector = row.substr(0, separator);
            const std::string expected = row.substr(separator + 1);
            if (vector.size() != circuit.primaryInputs.size() ||
                expected.size() != circuit.primaryOutputs.size()) {
                throw std::runtime_error("CircuitGraph result width differs for " + path);
            }
            const std::string actual = LogicSimulator::evaluate(circuit, vector);
            if (actual != expected) {
                throw std::runtime_error(path + " vector " + vector + ": CircuitGraph expected " +
                                         expected + ", C++ simulator returned " + actual);
            }
        }
        std::cout << path << ": " << count << " vectors match CircuitGraph\n";
    }

    std::string extra;
    if (std::getline(oracle, extra)) {
        throw std::runtime_error("unexpected extra CircuitGraph results");
    }
}

} // namespace

int main(int argc, char* argv[])
{
    if (argc < 4) {
        std::cerr << "Usage: test_logic_simulator <oracle.tsv> <benchmark.bench> ...\n";
        return 1;
    }

    try {
        const std::vector<std::string> benchmarks(argv + 2, argv + argc);
        testGateTypes();
        testC17(benchmarkNamed(benchmarks, "c17.bench").c_str());
        testC432(benchmarkNamed(benchmarks, "c432.bench").c_str());
        testReference(argv[1], benchmarks);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
