#pragma once

#include "domain/circuit.hpp"
#include "domain/fault.hpp"
#include "domain/five_valued_logic.hpp"

#include <cstddef>
#include <utility>
#include <vector>

namespace fatag::fan {

// Fujiwara's line classification. A line is bound when it is reachable from a
// fanout branch; everything else is free. A head line is a free line driving a
// bound one, and it is the deepest point the search ever needs to decide on:
// the fanin cone of a free line is a fanout-free tree, so any value on it can
// be justified from the primary inputs and that justification can never
// conflict with anything outside the cone.
//
// This argument holds only OUTSIDE the fault's output cone. Inside the cone a
// line carries a good and a faulty value, and the search must be free to put D
// or D-bar on it; deciding a single value there unifies the two sides and can
// turn a testable fault into a false redundancy. Compute() sees the fault-free
// circuit only, so callers must reclassify the cone as bound for the fault at
// hand -- FANStrategy::generate does this through bindFaultCone().
enum class LineType : unsigned char { Free, Head, Bound };

// Circuit facts that do not depend on the fault, computed once per run.
// lineType is the exception: compute() fills it from structure alone, and it is
// only valid once narrowed to the current fault's cone, as described above.
struct Structure {
    std::vector<LineType> lineType;
    std::vector<std::size_t> cc0, cc1;          // Cost of justifying 0 / 1.
    std::vector<std::size_t> distanceToOutput;  // Shortest gate count to a PO.
    std::vector<std::size_t> position;          // Index within the topological order.
    std::size_t infinity = 0;

    void compute(const Circuit& circuit);
};

// Bidirectional five-valued implication over the good/faulty value pair.
//
// Outside the fault's output cone the two sides are identical by construction,
// so they are kept unified there and only the cone carries two values. Values
// are asserted rather than derived, so a decision can land on an internal line;
// every assertion is intersected with what is already known and an empty
// intersection is a conflict. The trail undoes exactly what a decision changed.
class Engine {
public:
    Engine(const Circuit& circuit, const Fault& fault, const Structure& structure);

    // Sets up the fault site. Returns false when the fault is structurally
    // untestable (no path from the site to any output).
    bool prepare();

    // The frontier pools grow as implication discovers candidates, so undoing a
    // decision has to rewind them alongside the value trail.
    struct Mark {
        std::size_t trail = 0, dPool = 0, jPool = 0;
    };
    Mark checkpoint() const { return {trail_.size(), dPool_.size(), jPool_.size()}; }
    void restore(Mark mark);

    // Assert `bit` on the good side of `net`, then run implication to a
    // fixpoint. False means the assignment conflicts.
    bool decide(NetId net, Ternary bit);

    LogicPair value(NetId net) const { return value_[net]; }
    bool detected() const { return detected_; }

    // Gates carrying a fault effect on an input whose output is still open.
    // Each call rebuilds the exact set from the candidate pool.
    const std::vector<GateId>& dFrontier();
    // Bound gates whose output is assigned but not yet implied by their inputs.
    const std::vector<GateId>& unjustified();

    // True when some D-frontier gate still has an all-X path to an output.
    bool frontierObservable();

    // Justifies the free region behind the head lines and returns the primary
    // input cube. Only valid once the fault is detected and nothing bound is
    // left unjustified; free-line justification cannot fail.
    std::string justifyFreeLines();

    const Circuit& circuit() const { return circuit_; }
    const Structure& structure() const { return structure_; }
    NetId site() const { return site_; }
    Ternary stuck() const { return stuck_; }

private:
    const Circuit& circuit_;
    const Structure& structure_;
    const NetStem* stem_;
    const GateInputBranch* branch_;
    const PrimaryOutputBranch* tap_;
    Ternary stuck_;
    NetId site_;

    std::vector<LogicPair> value_;
    std::vector<char> inCone_;
    std::vector<std::pair<NetId, LogicPair>> trail_;

    std::vector<GateId> queue_;
    std::vector<char> queued_;
    // Append-only candidate pools plus the membership flags that keep them free
    // of duplicates. Reads filter a pool into a view without mutating it, so a
    // gate that stops qualifying can qualify again after a backtrack.
    std::vector<GateId> dPool_, jPool_;
    std::vector<char> inDPool_, inJPool_;
    std::vector<GateId> dView_, jView_;
    std::vector<char> xpathMemo_;
    std::vector<std::pair<NetId, std::size_t>> walkStack_;
    bool detected_ = false;
    bool conflict_ = false;

    bool set(NetId net, LogicPair wanted);
    void schedule(GateId gate);
    void scheduleAround(NetId net);
    bool propagate();
    bool implyGate(GateId gate);
    Ternary inputBit(const Gate& gate, GateId id, std::size_t pin, bool faulty) const;
    Ternary forwardSide(const Gate& gate, GateId id, bool faulty) const;
    bool backwardSide(const Gate& gate, GateId id, bool faulty);
    void noteFrontiers(GateId gate);
    bool observable(NetId net);
};

} // namespace fatag::fan
