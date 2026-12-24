#include "podem_strategy.hpp"
#include "search.hpp"
namespace fatag {
FaultATPGResult PODEMStrategy::generate(const Circuit& circuit, const Fault& fault,
                                       const ATPGConfig& config) const
{ return detail::searchFault(circuit, fault, config, true); }
} // namespace fatag
