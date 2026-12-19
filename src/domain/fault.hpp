#pragma once

#include "circuit.hpp"

#include <variant>

namespace fatag {

enum class StuckAt { Zero, One };

struct NetStem {
    NetId net;
};

struct GateInputBranch {
    NetId net;
    InputPin sink;
};

struct PrimaryOutputBranch {
    NetId net; // Each net has at most one primary-output tap.
};

using FaultSite = std::variant<NetStem, GateInputBranch, PrimaryOutputBranch>;

struct Fault {
    FaultSite site;
    StuckAt value;
};

} // namespace fatag
