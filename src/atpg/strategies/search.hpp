#pragma once
#include "atpg/atpg_strategy.hpp"
namespace fatag::detail {
FaultATPGResult searchFault(const Circuit&, const Fault&, const ATPGConfig&, bool podem);
} // namespace fatag::detail
