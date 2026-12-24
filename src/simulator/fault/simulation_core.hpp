#pragma once

#include "simulation_result.hpp"
#include "simulator/logic_simulator.hpp"
#include "domain/fault.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace fatag::detail {

enum class SiteKind { Stem, GateInput, OutputTap };

struct FaultLocation {
    SiteKind kind;
    NetId net;
    GateId gate;
    std::size_t pin;
    StuckAt stuck;
};

std::vector<std::vector<LogicValue>> parsePatterns(const Circuit& circuit,
                                                   const std::vector<TestPattern>& patterns);
std::vector<FaultLocation> validateFaults(const Circuit& circuit,
                                          const std::vector<Fault>& faults);
SimulationResult finishResult(std::vector<std::vector<std::size_t>> detectedByPattern,
                              std::size_t faultCount);
LogicValue scalarGate(GateType type, const std::vector<LogicValue>& inputs);

struct PackedValue {
    std::uint64_t ones = 0;
    std::uint64_t known = 0;
};

struct InjectionMask {
    std::uint64_t sa0 = 0;
    std::uint64_t sa1 = 0;
};

inline std::uint64_t activeMask(std::size_t lanes)
{
    return lanes == 64 ? ~std::uint64_t{0} : ((std::uint64_t{1} << lanes) - 1);
}

inline PackedValue inject(PackedValue value, InjectionMask mask, std::uint64_t active)
{
    const std::uint64_t forced = mask.sa0 | mask.sa1;
    value.ones = ((value.ones & ~forced) | mask.sa1) & active;
    value.known = (value.known | forced) & active;
    return value;
}

inline std::uint64_t differences(PackedValue good, PackedValue faulty,
                                 std::uint64_t active)
{
    return (good.ones ^ faulty.ones) & good.known & faulty.known & active;
}

template <class InputAt>
PackedValue packedGate(GateType type, std::size_t inputCount, std::uint64_t active,
                       InputAt inputAt)
{
    PackedValue result;
    switch (type) {
    case GateType::AND:
    case GateType::NAND: {
        std::uint64_t knownZero = 0, knownOne = active;
        for (std::size_t pin = 0; pin < inputCount; ++pin) {
            const auto value = inputAt(pin);
            knownZero |= value.known & ~value.ones;
            knownOne &= value.known & value.ones;
        }
        result.known = (knownZero | knownOne) & active;
        result.ones = type == GateType::AND ? knownOne : (~knownOne & result.known);
        break;
    }
    case GateType::OR:
    case GateType::NOR: {
        std::uint64_t knownOne = 0, knownZero = active;
        for (std::size_t pin = 0; pin < inputCount; ++pin) {
            const auto value = inputAt(pin);
            knownOne |= value.known & value.ones;
            knownZero &= value.known & ~value.ones;
        }
        result.known = (knownZero | knownOne) & active;
        result.ones = type == GateType::OR ? knownOne : (knownZero & result.known);
        break;
    }
    case GateType::XOR:
    case GateType::XNOR:
        result.known = active;
        for (std::size_t pin = 0; pin < inputCount; ++pin) {
            const auto value = inputAt(pin);
            result.known &= value.known;
            result.ones ^= value.ones;
        }
        result.ones = type == GateType::XOR ? (result.ones & result.known)
                                             : (~result.ones & result.known);
        break;
    case GateType::NOT: {
        const auto value = inputAt(0);
        result.known = value.known;
        result.ones = ~value.ones & value.known;
        break;
    }
    case GateType::BUFF:
        result = inputAt(0);
        break;
    }
    return result;
}

} // namespace fatag::detail
