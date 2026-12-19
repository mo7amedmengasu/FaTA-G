#pragma once

#include "scanner.hpp"

#include <cstddef>
#include <iosfwd>
#include <optional>
#include <string>
#include <vector>

namespace fatag {

// IDs index the corresponding vector in Circuit.
using NetId = std::size_t;
using GateId = std::size_t;

struct InputPin {
    GateId gate;
    std::size_t pin;
};

struct Net {
    std::string name;
    std::optional<GateId> driver; // A primary input has no gate driver.
    std::vector<InputPin> fanout; // A primary-output tap is tracked separately.
    bool isPrimaryOutput = false;
    std::size_t level = 0;

    std::size_t fanoutCount() const
    {
        return fanout.size() + isPrimaryOutput;
    }
};

struct Gate {
    GateType type;
    NetId output;
    std::vector<NetId> inputs;
    std::size_t line;
    std::size_t column;
};

struct Circuit {
    std::vector<Net> nets;
    std::vector<Gate> gates; // Gate declaration order.
    std::vector<NetId> primaryInputs; // INPUT declaration order, also used by vectors.
    std::vector<NetId> primaryOutputs; // OUTPUT declaration order.
    std::vector<GateId> topologicalOrder;
    std::size_t depth = 0;
};

// Reads and validates a combinational BENCH netlist. Throws ParseError on invalid input.
Circuit parseNetlist(std::istream& input);

} // namespace fatag
