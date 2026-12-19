#include "scanner.hpp"
#include "bench_keywords.hpp"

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
    if (bench::matchesKeyword(word, "INPUT")) {
        return TokenType::INPUT;
    }
    if (bench::matchesKeyword(word, "OUTPUT")) {
        return TokenType::OUTPUT;
    }
    if (bench::findGateType(word)) {
        return TokenType::GATE_TYPE;
    }
    return TokenType::IDENTIFIER;
}

} // namespace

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
