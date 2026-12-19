#pragma once

#include "circuit.hpp"

namespace fatag {

// Builds a simulator from the graph returned by parseNetlist.
// Pass a temporary or move the graph to transfer ownership.
LogicCircuit buildCircuit(Circuit parsed);

} // namespace fatag
