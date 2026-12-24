#pragma once

#include "domain/circuit.hpp"
#include "domain/fault.hpp"
#include "domain/five_valued_logic.hpp"

#include <cstddef>
#include <queue>
#include <utility>
#include <vector>

namespace fatag::detail {

NetId siteNet(const Fault& fault);
bool effect(LogicPair value);

// An XOR input repeated an even number of times cancels from its parity.
std::vector<NetId> oddInputs(const Gate& gate);

// Structural testability measures in the SCOAP style: the cost of justifying a
// zero or a one on each net. Both strategies order their choices with them.
struct Controllability {
    std::vector<std::size_t> zero, one;
    std::vector<std::size_t> distanceToOutput; // Shortest gate count to any PO.
    std::size_t infinity = 0;

    void compute(const Circuit& circuit);
};

// The search state as seen by a strategy. `nets` aliases the engine's live
// value array, so a snapshot is only valid until the next assignment.
struct Snapshot {
    const std::vector<LogicPair>* nets = nullptr;
    bool detected = false;
    bool potential = false;
    std::vector<GateId> dFrontier;

    const LogicPair& operator[](NetId net) const { return (*nets)[net]; }
};

// Forward values are kept in place. Each PI decision records only changed nets
// on a trail, and the event queue evaluates the gates affected by those
// changes; `restore` undoes a decision in time proportional to what it altered.
class IncrementalImplication {
public:
    IncrementalImplication(const Circuit& circuit, const Fault& fault);

    void prepare();
    std::size_t checkpoint() const { return trail_.size(); }
    void assignPI(NetId net, Ternary bit);
    void restore(std::size_t checkpoint);

    // Fills `out` in place so repeated calls do not allocate.
    void snapshot(Snapshot& out) const;

    const std::vector<LogicPair>& values() const { return values_; }
    NetId site() const { return site_; }
    Ternary stuck() const { return stuck_; }

    // True when some gate carrying the fault effect still has an all-X path to
    // a primary output. `memo` is a caller-owned scratch buffer of net width;
    // it is cleared on entry.
    bool anyFrontierObservable(const Snapshot& state, std::vector<char>& memo) const;

private:
    const Circuit& circuit_;
    const NetStem* stem_;
    const GateInputBranch* branch_;
    const PrimaryOutputBranch* tap_;
    Ternary stuck_;
    NetId site_;
    std::vector<LogicPair> values_;
    std::vector<std::size_t> position_;
    std::vector<bool> queued_;
    std::vector<GateId> reachableGates_;
    std::vector<std::pair<NetId, LogicPair>> trail_;
    std::priority_queue<std::pair<std::size_t, GateId>,
        std::vector<std::pair<std::size_t, GateId>>,
        std::greater<std::pair<std::size_t, GateId>>> events_;

    void schedule(NetId net);
    bool observable(NetId net, std::vector<char>& memo) const;
    Ternary evaluateSide(const Gate& gate, GateId id, bool faulty) const;
    LogicPair evaluate(GateId id) const;
};

} // namespace fatag::detail
