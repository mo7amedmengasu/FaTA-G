#pragma once

#include "domain/circuit.hpp"
#include "domain/fault.hpp"

#include <cstddef>
#include <string>

namespace fatag::sat {

enum class Verdict { Testable, Redundant, Unknown };

struct MiterResult {
    Verdict verdict = Verdict::Unknown;
    std::string cube;        // Fully specified PI bits when Testable.
    std::size_t conflicts = 0;
};

// Builds the single-fault miter -- the good circuit beside a faulty copy of the
// fault's output cone, asserting a difference at some primary output -- and
// solves it. Unsatisfiable is a complete redundancy proof; Unknown means the
// conflict budget ran out and the fault stays aborted.
MiterResult solveMiter(const Circuit& circuit, const Fault& fault,
                       std::size_t conflictBudget);

} // namespace fatag::sat
