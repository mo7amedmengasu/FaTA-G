#pragma once

#include "domain/circuit.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace fatag {

enum class LogicValue { Zero, One, X };

class LogicSimulator {
public:
    // Evaluates a circuit built by CircuitBuilder.
    // Input and output vectors follow BENCH declaration order.
    static std::string evaluate(const Circuit& circuit, std::string_view inputs);
    static std::vector<LogicValue> evaluate(const Circuit& circuit,
                                            const std::vector<LogicValue>& inputs);

    // Returns every net's value, indexed by NetId.
    static std::vector<LogicValue> evaluateNets(const Circuit& circuit,
                                                const std::vector<LogicValue>& inputs);
};

} // namespace fatag
