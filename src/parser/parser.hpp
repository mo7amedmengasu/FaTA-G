#pragma once

#include "parsed_netlist.hpp"

#include <iosfwd>

namespace fatag {

// Reads BENCH declarations and validates each statement.
ParsedNetlist parseNetlist(std::istream& input);

} // namespace fatag
