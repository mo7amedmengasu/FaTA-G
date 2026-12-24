#pragma once

#include "gate_type.hpp"

#include <optional>
#include <stdexcept>
#include <vector>

namespace fatag {

enum class FiveValue { Zero, One, X, D, DBar };
enum class Ternary { Zero, One, X };

// The pair representation also retains partial values such as (1,X), which
// cannot be represented by the five named values alone.
struct LogicPair {
    Ternary good = Ternary::X;
    Ternary faulty = Ternary::X;
};
inline bool operator==(LogicPair a, LogicPair b)
{ return a.good == b.good && a.faulty == b.faulty; }

inline LogicPair pairOf(FiveValue value)
{
    switch (value) {
    case FiveValue::Zero: return {Ternary::Zero, Ternary::Zero};
    case FiveValue::One: return {Ternary::One, Ternary::One};
    case FiveValue::D: return {Ternary::One, Ternary::Zero};
    case FiveValue::DBar: return {Ternary::Zero, Ternary::One};
    case FiveValue::X: return {};
    }
    throw std::logic_error("invalid five-valued logic value");
}

inline std::optional<FiveValue> fiveOf(LogicPair pair)
{
    if (pair.good == Ternary::X || pair.faulty == Ternary::X) {
        if (pair.good == Ternary::X && pair.faulty == Ternary::X) return FiveValue::X;
        return std::nullopt;
    }
    if (pair.good == pair.faulty)
        return pair.good == Ternary::One ? FiveValue::One : FiveValue::Zero;
    return pair.good == Ternary::One ? FiveValue::D : FiveValue::DBar;
}

inline bool compatible(LogicPair a, LogicPair b)
{
    return (a.good == Ternary::X || b.good == Ternary::X || a.good == b.good) &&
           (a.faulty == Ternary::X || b.faulty == Ternary::X || a.faulty == b.faulty);
}

inline std::optional<LogicPair> intersect(LogicPair a, LogicPair b)
{
    if (!compatible(a, b)) return std::nullopt;
    return LogicPair{a.good == Ternary::X ? b.good : a.good,
                     a.faulty == Ternary::X ? b.faulty : a.faulty};
}

inline Ternary invert(Ternary value)
{
    return value == Ternary::X ? value :
           value == Ternary::Zero ? Ternary::One : Ternary::Zero;
}

inline LogicPair invert(LogicPair value)
{
    return {invert(value.good), invert(value.faulty)};
}

inline FiveValue invert(FiveValue value)
{
    switch (value) {
    case FiveValue::Zero: return FiveValue::One;
    case FiveValue::One: return FiveValue::Zero;
    case FiveValue::X: return FiveValue::X;
    case FiveValue::D: return FiveValue::DBar;
    case FiveValue::DBar: return FiveValue::D;
    }
    throw std::logic_error("invalid five-valued logic value");
}

inline Ternary evaluateGate(GateType type, const std::vector<Ternary>& inputs)
{
    switch (type) {
    case GateType::NOT: return invert(inputs.at(0));
    case GateType::BUFF: return inputs.at(0);
    case GateType::AND:
    case GateType::NAND: {
        bool unknown = false;
        for (Ternary value : inputs) {
            if (value == Ternary::Zero)
                return type == GateType::AND ? Ternary::Zero : Ternary::One;
            unknown |= value == Ternary::X;
        }
        if (unknown) return Ternary::X;
        return type == GateType::AND ? Ternary::One : Ternary::Zero;
    }
    case GateType::OR:
    case GateType::NOR: {
        bool unknown = false;
        for (Ternary value : inputs) {
            if (value == Ternary::One)
                return type == GateType::OR ? Ternary::One : Ternary::Zero;
            unknown |= value == Ternary::X;
        }
        if (unknown) return Ternary::X;
        return type == GateType::OR ? Ternary::Zero : Ternary::One;
    }
    case GateType::XOR:
    case GateType::XNOR: {
        bool parity = type == GateType::XNOR;
        for (Ternary value : inputs) {
            if (value == Ternary::X) return Ternary::X;
            parity ^= value == Ternary::One;
        }
        return parity ? Ternary::One : Ternary::Zero;
    }
    }
    throw std::logic_error("invalid gate type");
}

inline LogicPair evaluateGate(GateType type, const std::vector<LogicPair>& inputs)
{
    std::vector<Ternary> good, faulty;
    good.reserve(inputs.size()); faulty.reserve(inputs.size());
    for (LogicPair input : inputs) { good.push_back(input.good); faulty.push_back(input.faulty); }
    return {evaluateGate(type, good), evaluateGate(type, faulty)};
}

inline FiveValue evaluateGate(GateType type, const std::vector<FiveValue>& inputs)
{
    std::vector<LogicPair> pairs;
    for (FiveValue input : inputs) pairs.push_back(pairOf(input));
    return fiveOf(evaluateGate(type, pairs)).value_or(FiveValue::X);
}

} // namespace fatag
