#include "errors.hpp"

#include <string>

namespace fatag {
namespace {

std::string formatError(ErrorCode code, std::size_t line, std::size_t column,
                        std::string_view message)
{
    const int number = static_cast<int>(code);
    std::string result = (number < 10 ? "ERROR E0" : "ERROR E") + std::to_string(number) +
                         " line " + std::to_string(line) + ": ";
    result += message;
    if (column != 0) {
        result += " at column " + std::to_string(column);
    }
    return result;
}

std::string describeCharacter(unsigned char character)
{
    if (character >= ' ' && character <= '~') {
        return "'" + std::string(1, static_cast<char>(character)) + "'";
    }
    return "byte " + std::to_string(character);
}

} // namespace

ParseError::ParseError(ErrorCode errorCode, std::size_t errorLine, std::size_t errorColumn,
                       std::string_view message)
    : std::runtime_error(formatError(errorCode, errorLine, errorColumn, message)),
      code(errorCode),
      line(errorLine),
      column(errorColumn)
{
}

ScanError::ScanError(std::size_t lineNumber, std::size_t columnNumber, unsigned char character)
    : ParseError(ErrorCode::MalformedLine, lineNumber, columnNumber,
                 "unexpected character " + describeCharacter(character))
{
}

} // namespace fatag
