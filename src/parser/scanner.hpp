#pragma once

#include "errors.hpp"

#include <cstddef>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>

namespace fatag {

enum class GateType { AND, OR, NOT, NAND, NOR, XOR, XNOR, BUFF };

// BENCH keywords and gate names use case-insensitive ASCII spelling.
bool matchesKeyword(std::string_view word, std::string_view uppercaseKeyword);
std::optional<GateType> findGateType(std::string_view word);

enum class TokenType {
    INPUT,
    OUTPUT,
    GATE_TYPE,
    IDENTIFIER,
    LEFT_PAREN,
    RIGHT_PAREN,
    COMMA,
    EQUAL,
    NEWLINE,
    END_OF_FILE
};

struct Token {
    TokenType type;
    std::string lexeme;
    std::size_t line;
    std::size_t column;
};

class Scanner {
public:
    // The input stream must outlive the scanner. Line and column numbers start at 1.
    explicit Scanner(std::istream& input);
    Scanner(const Scanner&) = delete;
    Scanner& operator=(const Scanner&) = delete;

    // Preserves word spelling and returns one NEWLINE token per line ending.
    // Throws ScanError on an unexpected character.
    Token next();

private:
    Token readWord(char first, std::size_t startColumn);
    void skipComment();

    std::istream& input_;
    std::size_t line_ = 1;
    std::size_t column_ = 1;
};

} // namespace fatag
