#pragma once

#include "atpg_config.hpp"
#include "atpg_result.hpp"
#include "domain/circuit.hpp"
#include "domain/fault.hpp"

namespace fatag {

class IATPGStrategy {
public:
    virtual ~IATPGStrategy() = default;
    virtual FaultATPGResult generate(const Circuit& circuit, const Fault& fault,
                                     const ATPGConfig& config) const = 0;
};

} // namespace fatag
