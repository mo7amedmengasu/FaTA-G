#pragma once

#include "domain/fault.hpp"

#include <cstddef>
#include <vector>

namespace fatag
{

    enum class CollapseMode
    {
        Equivalence,
        Dominance,
        Both
    };

    enum class RemovalReason
    {
        Equivalent,
        Dominated,
        EquivalentAndDominated
    };

    struct RemovedFault
    {
        std::size_t originalIndex;
        std::size_t equivalenceRepresentativeIndex; // May itself be removed by dominance.
        std::size_t retainedIndex;                  // Original index of a retained fault.
        RemovalReason reason;
    };

    struct DominanceImplication
    {
        std::size_t harderIndex; // Original index of the source class representative.
        std::size_t easierIndex; // Original index of the target class representative.
        GateId gate;
        std::size_t pin;
    };

    struct CollapseResult
    {
        std::vector<Fault> retainedFaults;
        std::vector<std::size_t> retainedIndices;           // In original fault-list order.
        std::vector<std::size_t> equivalenceRepresentative; // One entry per original fault.
        std::vector<std::size_t> retainedFor;               // Detection of this retained fault implies detection of the original.
        std::vector<RemovedFault> removed;
        std::vector<DominanceImplication> dominanceImplications;
    };

    class FaultCollapser
    {
    public:
        // Does not change the circuit or original fault list. A dominated fault
        // needs independent ATPG fallback if its retained harder fault is untestable.
        static CollapseResult collapse(const Circuit &circuit, const std::vector<Fault> &faults,
                                       CollapseMode mode);
    };

} // namespace fatag
