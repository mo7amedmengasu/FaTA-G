#pragma once

#include "domain/fault.hpp"

#include <vector>

namespace fatag {

class FaultGenerator {
public:
    // Visits nets by ID, with each stem first, then gate pins in fanout order,
    // then the primary-output branch if present. Each site has SA0 then SA1.
    static std::vector<Fault> generate(const Circuit& circuit);
};

} // namespace fatag
