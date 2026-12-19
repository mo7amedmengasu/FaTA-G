#pragma once

#include <cstddef>
#include <stdexcept>
#include <string_view>

namespace fatag {

struct SourceLocation {
    std::size_t line = 1;
    std::size_t column = 1;
};

enum class ErrorCode {
    UnknownGate = 1,
    MalformedLine = 2,
    WrongInputCount = 3,
    DuplicateDriver = 4,
    UndrivenNet = 5,
    MissingOutputNet = 6,
    CombinationalLoop = 7,
    DuplicateDeclaration = 8,
    MissingDeclaration = 9,
    UnsupportedConstruct = 10
};

class ParseError : public std::runtime_error {
public:
    ParseError(ErrorCode code, std::size_t line, std::size_t column, std::string_view message);

    const ErrorCode code;
    const std::size_t line;
    const std::size_t column;
};

class ScanError : public ParseError {
public:
    ScanError(std::size_t line, std::size_t column, unsigned char character);
};

} // namespace fatag
