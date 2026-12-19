#include "circuit/circuit_builder.hpp"
#include "parser/parser.hpp"
#include "parser/scanner.hpp"
#include "simulator/logic_simulator.hpp"

#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {

using fatag::GateType;
using fatag::TokenType;

std::string_view tokenName(TokenType type)
{
    switch (type) {
    case TokenType::INPUT: return "INPUT";
    case TokenType::OUTPUT: return "OUTPUT";
    case TokenType::GATE_TYPE: return "GATE_TYPE";
    case TokenType::IDENTIFIER: return "IDENTIFIER";
    case TokenType::LEFT_PAREN: return "LEFT_PAREN";
    case TokenType::RIGHT_PAREN: return "RIGHT_PAREN";
    case TokenType::COMMA: return "COMMA";
    case TokenType::EQUAL: return "EQUAL";
    case TokenType::NEWLINE: return "NEWLINE";
    case TokenType::END_OF_FILE: return "END_OF_FILE";
    }
    return "UNKNOWN";
}

std::string_view gateName(GateType type)
{
    switch (type) {
    case GateType::AND: return "AND";
    case GateType::OR: return "OR";
    case GateType::NOT: return "NOT";
    case GateType::NAND: return "NAND";
    case GateType::NOR: return "NOR";
    case GateType::XOR: return "XOR";
    case GateType::XNOR: return "XNOR";
    case GateType::BUFF: return "BUFF";
    }
    return "UNKNOWN";
}

void printTokens(std::istream& input)
{
    std::cout << "SCANNER OUTPUT\n"
                 "Line:Column  Token Type  Lexeme\n";
    fatag::Scanner scanner(input);
    while (true) {
        const fatag::Token token = scanner.next();
        const std::string_view lexeme = token.type == TokenType::NEWLINE
                                            ? "\\n"
                                            : std::string_view(token.lexeme);
        std::cout << token.line << ':' << token.column << "  " << tokenName(token.type)
                  << "  \"" << lexeme << "\"\n";
        if (token.type == TokenType::END_OF_FILE) {
            break;
        }
    }
}

void printNetNames(const fatag::Circuit& circuit, const std::vector<fatag::NetId>& ids)
{
    std::string_view separator;
    for (fatag::NetId id : ids) {
        std::cout << separator << circuit.nets[id].name;
        separator = ", ";
    }
}

void printCircuit(const fatag::Circuit& circuit)
{
    std::cout << "\nCIRCUIT GRAPH\n"
              << "Primary inputs (" << circuit.primaryInputs.size() << "): ";
    printNetNames(circuit, circuit.primaryInputs);
    std::cout << "\nPrimary outputs (" << circuit.primaryOutputs.size() << "): ";
    printNetNames(circuit, circuit.primaryOutputs);
    std::cout << "\nNets: " << circuit.nets.size()
              << "\nGates: " << circuit.gates.size()
              << "\nDepth: " << circuit.depth
              << "\nGates in topological order\n";

    for (fatag::GateId id : circuit.topologicalOrder) {
        const auto& gate = circuit.gates[id];
        const auto& output = circuit.nets[gate.output];
        std::cout << "  " << output.name << " = " << gateName(gate.type) << '(';
        printNetNames(circuit, gate.inputs);
        std::cout << ")  [level " << output.level << ", line " << gate.line << "]\n";
    }
}

} // namespace

int main(int argc, char* argv[])
{
    if (argc > 3) {
        std::cerr << "Usage: fata-g [netlist.bench [input-vector]]\n";
        return 1;
    }

    const char* path = argc >= 2 ? argv[1] : "src/benchmarks/c17.bench";
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        std::cerr << "Could not open netlist '" << path << "'\n";
        return 1;
    }

    try {
        std::cout << "Netlist: " << path << "\n\n";
        printTokens(input);

        // The scanner consumed the file. Rewind so the parser can scan it again.
        input.clear();
        input.seekg(0, std::ios::beg);
        if (!input) {
            std::cerr << "Could not rewind netlist '" << path << "'\n";
            return 1;
        }

        const auto netlist = fatag::parseNetlist(input);
        const auto circuit = fatag::CircuitBuilder::build(netlist);
        printCircuit(circuit);
        if (argc == 3) {
            const auto outputs = fatag::LogicSimulator::evaluate(circuit, argv[2]);
            std::cout << "\nSIMULATION OUTPUT\n"
                      << "Input vector: " << argv[2] << '\n'
                      << "Output vector: " << outputs << '\n';
        }
    } catch (const fatag::ParseError& error) {
        std::cerr << error.what() << '\n';
        return error.code == fatag::ErrorCode::MalformedLine ? 2 : 3;
    } catch (const std::ios_base::failure& error) {
        std::cerr << error.what() << '\n';
        return 1;
    } catch (const std::invalid_argument& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
