#include "scanner.hpp"

#include <istream>
#include <utility>

namespace fatag {
namespace {

constexpr int endOfStream = std::char_traits<char>::eof();

bool isWordCharacter(int character)
{
    return (character >= 'a' && character <= 'z') ||
           (character >= 'A' && character <= 'Z') ||
           (character >= '0' && character <= '9') ||
           character == '_' || character == '.' || character == '[' ||
           character == ']' || character == '$';
}

TokenType classifyWord(std::string_view word)
{
    if (matchesKeyword(word, "INPUT")) {
        return TokenType::INPUT;
    }
    if (matchesKeyword(word, "OUTPUT")) {
        return TokenType::OUTPUT;
    }
    if (findGateType(word)) {
        return TokenType::GATE_TYPE;
    }
    return TokenType::IDENTIFIER;
}

} // namespace

bool matchesKeyword(std::string_view word, std::string_view uppercaseKeyword)
{
    if (word.size() != uppercaseKeyword.size()) {
        return false;
    }

    for (std::size_t index = 0; index < word.size(); ++index) {
        char character = word[index];
        if (character >= 'a' && character <= 'z') {
            character = static_cast<char>(character - 'a' + 'A');
        }
        if (character != uppercaseKeyword[index]) {
            return false;
        }
    }
    return true;
}

std::optional<GateType> findGateType(std::string_view word)
{
    constexpr std::pair<std::string_view, GateType> names[] = {
        {"AND", GateType::AND}, {"OR", GateType::OR}, {"NOT", GateType::NOT},
        {"NAND", GateType::NAND}, {"NOR", GateType::NOR}, {"XOR", GateType::XOR},
        {"XNOR", GateType::XNOR}, {"BUFF", GateType::BUFF}, {"BUF", GateType::BUFF}
    };
    for (const auto& [name, type] : names) {
        if (matchesKeyword(word, name)) {
            return type;
        }
    }
    return std::nullopt;
}

Scanner::Scanner(std::istream& input) : input_(input)
{
}

Token Scanner::next()
{
    while (true) {
        const int character = input_.get();
        if (character == endOfStream) {
            if (input_.bad() || !input_.eof()) {
                throw std::ios_base::failure("could not read BENCH input");
            }
            return {TokenType::END_OF_FILE, "", line_, column_};
        }

        const std::size_t startColumn = column_++;
        switch (character) {
        case ' ':
        case '\t':
        case '\f':
        case '\v':
            continue;
        case '#':
            skipComment();
            continue;
        case '\r':
            if (input_.peek() == '\n') {
                input_.get();
            }
            [[fallthrough]];
        case '\n':
            column_ = 1;
            return {TokenType::NEWLINE, "\n", line_++, startColumn};
        case '(':
            return {TokenType::LEFT_PAREN, "(", line_, startColumn};
        case ')':
            return {TokenType::RIGHT_PAREN, ")", line_, startColumn};
        case ',':
            return {TokenType::COMMA, ",", line_, startColumn};
        case '=':
            return {TokenType::EQUAL, "=", line_, startColumn};
        default:
            if (isWordCharacter(character)) {
                return readWord(static_cast<char>(character), startColumn);
            }
            throw ScanError(line_, startColumn, static_cast<unsigned char>(character));
        }
    }
}

Token Scanner::readWord(char first, std::size_t startColumn)
{
    std::string lexeme(1, first);
    while (isWordCharacter(input_.peek())) {
        lexeme.push_back(static_cast<char>(input_.get()));
        ++column_;
    }

    const TokenType type = classifyWord(lexeme);
    return {type, std::move(lexeme), line_, startColumn};
}

void Scanner::skipComment()
{
    while (true) {
        const int character = input_.peek();
        if (character == endOfStream || character == '\r' || character == '\n') {
            return;
        }
        input_.get();
        ++column_;
    }
}

} // namespace fatag
