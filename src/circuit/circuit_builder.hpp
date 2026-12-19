#pragma once

#include "domain/circuit.hpp"
#include "parser/parsed_netlist.hpp"

namespace fatag {

class CircuitBuilder {
public:
    // Resolves locally valid declarations from parseNetlist into a levelized circuit.
    static Circuit build(const ParsedNetlist& netlist);
};

} // namespace fatag
