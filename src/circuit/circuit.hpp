#pragma once

#include "parser/parser.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace fatag {

enum class LogicValue { Zero, One, X };

class LogicCircuit {
public:
    const Circuit& graph() const noexcept;

    // Input and output vectors follow BENCH declaration order.
    std::string evaluate(std::string_view inputs) const;
    std::vector<LogicValue> evaluate(const std::vector<LogicValue>& inputs) const;

    // Returns every net's value, indexed by NetId.
    std::vector<LogicValue> evaluateNets(const std::vector<LogicValue>& inputs) const;

private:
    explicit LogicCircuit(Circuit graph);
    friend LogicCircuit buildCircuit(Circuit parsed);

    Circuit graph_;
};

} // namespace fatag
