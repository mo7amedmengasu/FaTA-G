#include "parser.hpp"
#include "bench_keywords.hpp"
#include "scanner.hpp"

#include <utility>

namespace fatag {
namespace {

[[noreturn]] void fail(ErrorCode code, const Token& token, std::string_view message)
{
    throw ParseError(code, token.line, token.column, message);
}

bool isWord(TokenType type)
{
    return type == TokenType::IDENTIFIER || type == TokenType::INPUT ||
           type == TokenType::OUTPUT || type == TokenType::GATE_TYPE;
}

class NetlistParser {
public:
    explicit NetlistParser(std::istream& input) : scanner_(input), current_(scanner_.next())
    {
    }

    ParsedNetlist parse()
    {
        ParsedNetlist netlist;
        while (current_.type != TokenType::END_OF_FILE) {
            if (!match(TokenType::NEWLINE)) {
                netlist.declarations.push_back(parseStatement());
            }
        }
        netlist.endOfFile = {current_.line, current_.column};
        return netlist;
    }

private:
    bool match(TokenType type)
    {
        if (current_.type != type) {
            return false;
        }
        current_ = scanner_.next();
        return true;
    }

    void expect(TokenType type, std::string_view message)
    {
        if (!match(type)) {
            fail(ErrorCode::MalformedLine, current_, message);
        }
    }

    Token readWord(std::string_view message)
    {
        if (!isWord(current_.type)) {
            fail(ErrorCode::MalformedLine, current_, message);
        }
        Token word = std::move(current_);
        current_ = scanner_.next();
        return word;
    }

    void expectLineEnd() const
    {
        if (current_.type != TokenType::NEWLINE && current_.type != TokenType::END_OF_FILE) {
            fail(ErrorCode::MalformedLine, current_, "expected end of line");
        }
    }

    Declaration parseStatement()
    {
        Token first = readWord("expected INPUT, OUTPUT or gate output net");
        const bool declaration = first.type == TokenType::INPUT || first.type == TokenType::OUTPUT;
        if (declaration && current_.type != TokenType::EQUAL) {
            return parsePort(first);
        }
        if (current_.type == TokenType::LEFT_PAREN && bench::matchesKeyword(first.lexeme, "DFF")) {
            fail(ErrorCode::UnsupportedConstruct, first, "DFF is unsupported in combinational BENCH");
        }
        return parseGate({std::move(first.lexeme), {first.line, first.column}});
    }

    Declaration parsePort(const Token& keyword)
    {
        expect(TokenType::LEFT_PAREN, "expected '(' after declaration keyword");
        Token net = readWord("expected a net name");
        expect(TokenType::RIGHT_PAREN, "expected ')' after net name");
        expectLineEnd();

        NetName name{std::move(net.lexeme), {net.line, net.column}};
        const SourceLocation location{keyword.line, keyword.column};
        if (keyword.type == TokenType::INPUT) {
            return PrimaryInputDeclaration{std::move(name), location};
        }
        return PrimaryOutputDeclaration{std::move(name), location};
    }

    GateDeclaration parseGate(NetName output)
    {
        expect(TokenType::EQUAL, "expected '=' after gate output net");
        const Token name = readWord("expected a gate type");
        expect(TokenType::LEFT_PAREN, "expected '(' after gate type");
        auto arguments = parseArgumentList();
        expect(TokenType::RIGHT_PAREN, "expected ')' after gate inputs");
        expectLineEnd();

        if (bench::matchesKeyword(name.lexeme, "DFF")) {
            fail(ErrorCode::UnsupportedConstruct, name, "DFF is unsupported in combinational BENCH");
        }
        const auto type = bench::findGateType(name.lexeme);
        if (!type) {
            fail(ErrorCode::UnknownGate, name, "unknown gate type '" + name.lexeme + "'");
        }

        const bool unary = *type == GateType::NOT || *type == GateType::BUFF;
        if (unary ? arguments.size() != 1 : arguments.size() < 2) {
            fail(ErrorCode::WrongInputCount, name, "'" + name.lexeme + "'" +
                 (unary ? " requires exactly one input" : " requires at least two inputs"));
        }

        return {*type, std::move(output), std::move(arguments), {name.line, name.column}};
    }

    std::vector<NetName> parseArgumentList()
    {
        std::vector<NetName> arguments;
        if (current_.type != TokenType::RIGHT_PAREN) {
            do {
                Token input = readWord("expected a gate input net");
                arguments.push_back({std::move(input.lexeme), {input.line, input.column}});
            } while (match(TokenType::COMMA));
        }
        return arguments;
    }

    Scanner scanner_;
    Token current_;
};

} // namespace

ParsedNetlist parseNetlist(std::istream& input)
{
    return NetlistParser(input).parse();
}

} // namespace fatag
