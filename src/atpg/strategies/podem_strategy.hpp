#pragma once
#include "atpg/atpg_strategy.hpp"
namespace fatag {
class PODEMStrategy final : public IATPGStrategy {
public:
    FaultATPGResult generate(const Circuit&, const Fault&, const ATPGConfig&) const override;
};
} // namespace fatag
