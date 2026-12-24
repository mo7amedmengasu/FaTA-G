#pragma once
#include "atpg/atpg_strategy.hpp"
namespace fatag {
// Complete ATPG by reduction to propositional satisfiability. Used on its own
// with --algorithm sat, and as the fallback for faults a structural search
// abandons on its backtrack limit.
class SATStrategy : public IATPGStrategy {
public:
    FaultATPGResult generate(const Circuit&, const Fault&, const ATPGConfig&) const override;
};
} // namespace fatag
