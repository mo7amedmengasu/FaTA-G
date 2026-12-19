#include "parser/parser.hpp"

#include <cstddef>
#include <exception>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>

namespace {

using fatag::ErrorCode;
using fatag::GateDeclaration;
using fatag::GateType;
using fatag::NetName;
using fatag::PrimaryInputDeclaration;
using fatag::PrimaryOutputDeclaration;
using fatag::SourceLocation;

void require(bool condition, const std::string& message)
{
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void expectLocation(SourceLocation actual, SourceLocation expected)
{
    require(actual.line == expected.line && actual.column == expected.column,
            "expected location " + std::to_string(expected.line) + ":" +
            std::to_string(expected.column) + ", got " + std::to_string(actual.line) +
            ":" + std::to_string(actual.column));
}

void expectName(const NetName& actual, std::string_view name, SourceLocation location)
{
    require(actual.name == name, "expected net '" + std::string(name) + "', got '" + actual.name + "'");
    expectLocation(actual.location, location);
}

void testDeclarations()
{
    std::istringstream input(
        "  output(Z)\r\n"
        " Z = xNoR(a, A, a)\r\n"
        "\tINPUT(a)\r\n"
        "INPUT(A)\r\n"
        "b = buf(Z)\r\n"
        "OuTpUt(b)");
    const auto parsed = fatag::parseNetlist(input);
    const auto& declarations = parsed.declarations;
    require(declarations.size() == 6, "expected six declarations in source order");

    const auto& output = std::get<PrimaryOutputDeclaration>(declarations[0]);
    expectLocation(output.location, {1, 3});
    expectName(output.net, "Z", {1, 10});

    const auto& xnor = std::get<GateDeclaration>(declarations[1]);
    require(xnor.type == GateType::XNOR && xnor.inputs.size() == 3, "expected a three-input XNOR");
    expectName(xnor.output, "Z", {2, 2});
    expectLocation(xnor.typeLocation, {2, 6});
    expectName(xnor.inputs[0], "a", {2, 11});
    expectName(xnor.inputs[1], "A", {2, 14});
    expectName(xnor.inputs[2], "a", {2, 17});

    const auto& lower = std::get<PrimaryInputDeclaration>(declarations[2]);
    expectLocation(lower.location, {3, 2});
    expectName(lower.net, "a", {3, 8});
    expectName(std::get<PrimaryInputDeclaration>(declarations[3]).net, "A", {4, 7});

    const auto& buffer = std::get<GateDeclaration>(declarations[4]);
    require(buffer.type == GateType::BUFF && buffer.inputs.size() == 1, "expected BUF alias");
    expectName(buffer.output, "b", {5, 1});
    expectName(buffer.inputs[0], "Z", {5, 9});
    expectName(std::get<PrimaryOutputDeclaration>(declarations[5]).net, "b", {6, 8});
    expectLocation(parsed.endOfFile, {6, 10});
}

void testC17(const char* path)
{
    std::ifstream input(path, std::ios::binary);
    require(static_cast<bool>(input), "could not open c17 fixture");
    const auto parsed = fatag::parseNetlist(input);
    require(parsed.declarations.size() == 13, "wrong number of c17 declarations");
    expectName(std::get<PrimaryInputDeclaration>(parsed.declarations[0]).net, "1", {7, 7});
    expectName(std::get<PrimaryOutputDeclaration>(parsed.declarations[5]).net, "22", {13, 8});
    const auto& gate = std::get<GateDeclaration>(parsed.declarations[7]);
    require(gate.type == GateType::NAND && gate.inputs.size() == 2, "expected c17's first NAND");
    expectName(gate.output, "10", {16, 1});
    expectName(gate.inputs[0], "1", {16, 11});
    expectName(gate.inputs[1], "3", {16, 14});
}

void testDeferredSemantics()
{
    std::istringstream input(
        "INPUT(a)\nINPUT(a)\nOUTPUT(y)\nOUTPUT(y)\ny = NOT(y)\nz = NOT(missing)\n");
    const auto parsed = fatag::parseNetlist(input);
    require(parsed.declarations.size() == 6, "parser should retain all syntactically valid declarations");

    std::istringstream empty;
    const auto emptyNetlist = fatag::parseNetlist(empty);
    require(emptyNetlist.declarations.empty(), "expected an empty declaration list");
    expectLocation(emptyNetlist.endOfFile, {1, 1});
}

struct ErrorCase {
    const char* text;
    ErrorCode code;
    SourceLocation location;
};

void testDiagnostics()
{
    constexpr ErrorCase cases[] = {
        {"y = BAD(a)", ErrorCode::UnknownGate, {1, 5}},
        {"y = NOT(a", ErrorCode::MalformedLine, {1, 10}},
        {"y = AND(,a)", ErrorCode::MalformedLine, {1, 9}},
        {"y = AND(a,)", ErrorCode::MalformedLine, {1, 11}},
        {"INPUT(a) OUTPUT(a)", ErrorCode::MalformedLine, {1, 10}},
        {"y NOT(a)", ErrorCode::MalformedLine, {1, 3}},
        {"y = NOT(@)", ErrorCode::MalformedLine, {1, 9}},
        {"INPUT(a)\nINPUT(a)\ny = NAND(a,)", ErrorCode::MalformedLine, {3, 12}},
        {"y = AND()", ErrorCode::WrongInputCount, {1, 5}},
        {"y = XOR(a)", ErrorCode::WrongInputCount, {1, 5}},
        {"y = NOT(a,a)", ErrorCode::WrongInputCount, {1, 5}},
        {"y = dFf(a)", ErrorCode::UnsupportedConstruct, {1, 5}},
        {"DFF(a)", ErrorCode::UnsupportedConstruct, {1, 1}}
    };

    for (const auto& expected : cases) {
        std::istringstream input(expected.text);
        try {
            fatag::parseNetlist(input);
        } catch (const fatag::ParseError& error) {
            require(error.code == expected.code, std::string(expected.text) + ": " + error.what());
            expectLocation({error.line, error.column}, expected.location);
            continue;
        }
        throw std::runtime_error("expected parser error for " + std::string(expected.text));
    }
}

} // namespace

int main(int argc, char* argv[])
{
    if (argc != 2) {
        std::cerr << "Usage: test_parser <c17.bench>\n";
        return 1;
    }

    try {
        testDeclarations();
        testC17(argv[1]);
        testDeferredSemantics();
        testDiagnostics();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
