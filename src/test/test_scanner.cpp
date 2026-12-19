#include "parser/scanner.hpp"

#include <cstddef>
#include <exception>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {

using fatag::Scanner;
using fatag::Token;
using fatag::TokenType;
using Counts = std::map<std::string, std::size_t>;

void expectTokens(Scanner& scanner, std::initializer_list<Token> expectedTokens)
{
    for (const Token& expected : expectedTokens) {
        const Token actual = scanner.next();
        if (actual.type != expected.type || actual.lexeme != expected.lexeme ||
            actual.line != expected.line || actual.column != expected.column) {
            throw std::runtime_error(
                "line " + std::to_string(expected.line) + ", column " +
                std::to_string(expected.column) + ": expected lexeme '" +
                expected.lexeme + "' (token type " + std::to_string(static_cast<int>(expected.type)) +
                "), got '" + actual.lexeme + "' (token type " +
                std::to_string(static_cast<int>(actual.type)) + ") at line " +
                std::to_string(actual.line) + ", column " + std::to_string(actual.column));
        }
    }
}

void testTokenSequence()
{
    std::istringstream input(
        "# @\r\n"
        "\tInPuT(Net._$[2]) # @\r\n"
        "\r\n"
        "ouTPUT(G22gat)\n"
        "G22gat = nAnD(2, Net._$[2])");
    Scanner scanner(input);
    expectTokens(scanner, {
        {TokenType::NEWLINE, "\n", 1, 4},
        {TokenType::INPUT, "InPuT", 2, 2},
        {TokenType::LEFT_PAREN, "(", 2, 7},
        {TokenType::IDENTIFIER, "Net._$[2]", 2, 8},
        {TokenType::RIGHT_PAREN, ")", 2, 17},
        {TokenType::NEWLINE, "\n", 2, 22},
        {TokenType::NEWLINE, "\n", 3, 1},
        {TokenType::OUTPUT, "ouTPUT", 4, 1},
        {TokenType::LEFT_PAREN, "(", 4, 7},
        {TokenType::IDENTIFIER, "G22gat", 4, 8},
        {TokenType::RIGHT_PAREN, ")", 4, 14},
        {TokenType::NEWLINE, "\n", 4, 15},
        {TokenType::IDENTIFIER, "G22gat", 5, 1},
        {TokenType::EQUAL, "=", 5, 8},
        {TokenType::GATE_TYPE, "nAnD", 5, 10},
        {TokenType::LEFT_PAREN, "(", 5, 14},
        {TokenType::IDENTIFIER, "2", 5, 15},
        {TokenType::COMMA, ",", 5, 16},
        {TokenType::IDENTIFIER, "Net._$[2]", 5, 18},
        {TokenType::RIGHT_PAREN, ")", 5, 27},
        {TokenType::END_OF_FILE, "", 5, 28},
        {TokenType::END_OF_FILE, "", 5, 28}
    });
}

void testWordClassification()
{
    std::istringstream input("aNd NaNd Or nOr Xor xNoR nOt BUFF BuF AND2 Input_net DFF # @");
    Scanner scanner(input);
    expectTokens(scanner, {
        {TokenType::GATE_TYPE, "aNd", 1, 1},
        {TokenType::GATE_TYPE, "NaNd", 1, 5},
        {TokenType::GATE_TYPE, "Or", 1, 10},
        {TokenType::GATE_TYPE, "nOr", 1, 13},
        {TokenType::GATE_TYPE, "Xor", 1, 17},
        {TokenType::GATE_TYPE, "xNoR", 1, 21},
        {TokenType::GATE_TYPE, "nOt", 1, 26},
        {TokenType::GATE_TYPE, "BUFF", 1, 30},
        {TokenType::GATE_TYPE, "BuF", 1, 35},
        {TokenType::IDENTIFIER, "AND2", 1, 39},
        {TokenType::IDENTIFIER, "Input_net", 1, 44},
        {TokenType::IDENTIFIER, "DFF", 1, 54},
        {TokenType::END_OF_FILE, "", 1, 61}
    });
}

void testInvalidCharacter()
{
    std::istringstream input("\r\n \t@");
    Scanner scanner(input);
    expectTokens(scanner, {{TokenType::NEWLINE, "\n", 1, 1}});

    try {
        scanner.next();
    } catch (const fatag::ScanError& error) {
        if (error.line == 2 && error.column == 3 &&
            std::string(error.what()) == "ERROR E02 line 2: unexpected character '@' at column 3") {
            return;
        }
        throw std::runtime_error("unexpected scanner diagnostic: " + std::string(error.what()));
    }
    throw std::runtime_error("expected a scan error for '@' on line 2");
}

void expectCount(const std::string& label, std::size_t actual, std::size_t expected)
{
    if (actual != expected) {
        throw std::runtime_error(label + ": expected " + std::to_string(expected) +
                                 ", got " + std::to_string(actual));
    }
}

struct BenchmarkCounts {
    std::size_t inputs;
    std::size_t outputs;
    std::size_t identifiers;
    std::size_t commas;
    std::size_t newlines;
    Counts gateTypes;
};

void testBenchmark(const char* path, const BenchmarkCounts& expected)
{
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::runtime_error("could not open " + std::string(path));
    }

    Scanner scanner(input);
    std::map<TokenType, std::size_t> tokenCounts;
    Counts gateTypes;
    for (Token token = scanner.next(); token.type != TokenType::END_OF_FILE; token = scanner.next()) {
        ++tokenCounts[token.type];
        if (token.type == TokenType::GATE_TYPE) {
            ++gateTypes[token.lexeme];
        }
    }

    const std::string prefix = std::string(path) + " ";
    std::size_t gates = 0;
    for (const auto& [name, count] : expected.gateTypes) {
        expectCount(prefix + name, gateTypes[name], count);
        gates += count;
    }
    const std::size_t statements = expected.inputs + expected.outputs + gates;
    expectCount(prefix + "INPUT", tokenCounts[TokenType::INPUT], expected.inputs);
    expectCount(prefix + "OUTPUT", tokenCounts[TokenType::OUTPUT], expected.outputs);
    expectCount(prefix + "GATE_TYPE", tokenCounts[TokenType::GATE_TYPE], gates);
    expectCount(prefix + "IDENTIFIER", tokenCounts[TokenType::IDENTIFIER], expected.identifiers);
    expectCount(prefix + "LEFT_PAREN", tokenCounts[TokenType::LEFT_PAREN], statements);
    expectCount(prefix + "RIGHT_PAREN", tokenCounts[TokenType::RIGHT_PAREN], statements);
    expectCount(prefix + "COMMA", tokenCounts[TokenType::COMMA], expected.commas);
    expectCount(prefix + "EQUAL", tokenCounts[TokenType::EQUAL], gates);
    expectCount(prefix + "NEWLINE", tokenCounts[TokenType::NEWLINE], expected.newlines);
}

} // namespace

int main(int argc, char* argv[])
{
    if (argc != 3) {
        std::cerr << "Usage: test_scanner <c17.bench> <c432.bench>\n";
        return 1;
    }

    try {
        testTokenSequence();
        testWordClassification();
        testInvalidCharacter();
        testBenchmark(argv[1], {5, 2, 25, 6, 21, {{"NAND", 6}}});
        testBenchmark(argv[2], {36, 7, 539, 176, 211,
                                {{"AND", 4}, {"NAND", 79}, {"NOR", 19}, {"NOT", 40}, {"XOR", 18}}});
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }

    std::cout << "Scanner tests passed for c17, c432, and lexical edge cases.\n";
}
