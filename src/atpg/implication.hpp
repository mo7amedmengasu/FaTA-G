#pragma once

#include "domain/circuit.hpp"
#include "domain/fault.hpp"
#include "domain/five_valued_logic.hpp"
#include <string>
#include <vector>

namespace fatag {

struct ImplicationState {
    std::vector<LogicPair> nets;
    bool detected = false;
    bool potential = false;
    std::vector<GateId> dFrontier;
};

ImplicationState imply(const Circuit& circuit, const Fault& fault,
                       const std::string& piCube);

} // namespace fatag
