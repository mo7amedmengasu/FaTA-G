#pragma once

#include "domain/gate_type.hpp"

#include <cstddef>
#include <optional>
#include <string_view>
#include <utility>

namespace fatag::bench {

inline bool matchesKeyword(std::string_view word, std::string_view uppercaseKeyword)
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

inline std::optional<GateType> findGateType(std::string_view word)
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

} // namespace fatag::bench
