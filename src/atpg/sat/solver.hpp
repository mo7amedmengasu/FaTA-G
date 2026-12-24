#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace fatag::sat {

// Literals are encoded as 2 * variable + sign, so negation is a bit flip.
using Lit = int;

inline Lit makeLit(int variable, bool negated) { return 2 * variable + (negated ? 1 : 0); }
inline int variableOf(Lit literal) { return literal >> 1; }
inline bool isNegated(Lit literal) { return (literal & 1) != 0; }
inline Lit negate(Lit literal) { return literal ^ 1; }

enum class Outcome { Satisfiable, Unsatisfiable, Budget };

// A conflict-driven clause-learning solver: two-watched-literal propagation,
// first-UIP learning with non-chronological backjumping, activity-ordered
// decisions with phase saving, and Luby restarts. It is deliberately small; the
// only client is the per-fault miter, which is a few tens of thousands of
// clauses at most.
class Solver {
public:
    int newVariable();
    int variableCount() const { return static_cast<int>(assignment_.size()); }

    // Returns false when the clause makes the formula trivially unsatisfiable.
    bool addClause(std::vector<Lit> literals);

    // `conflictBudget` of 0 means unlimited. A Budget outcome leaves the
    // formula undecided, which callers must not read as a redundancy proof.
    Outcome solve(std::size_t conflictBudget = 0);

    // Valid only after a Satisfiable outcome.
    bool value(int variable) const { return assignment_[variable] == 1; }

    std::size_t conflicts() const { return conflicts_; }

private:
    struct Watcher {
        std::size_t clause;
        Lit blocker;
    };

    std::vector<std::vector<Lit>> clauses_;
    std::vector<std::vector<Watcher>> watches_; // Indexed by literal.
    std::vector<std::int8_t> assignment_;       // -1 unassigned, 0 false, 1 true.
    std::vector<std::int8_t> savedPhase_;
    std::vector<std::size_t> reason_;           // Clause index, or noReason.
    std::vector<int> level_;
    std::vector<Lit> trail_;
    std::vector<std::size_t> trailLimits_;
    std::vector<char> seen_;
    std::vector<double> activity_;
    std::vector<int> heap_, heapPosition_;
    std::size_t propagateHead_ = 0;
    std::size_t conflicts_ = 0;
    double activityIncrement_ = 1.0;
    bool unsatisfiable_ = false;

    static constexpr std::size_t noReason = static_cast<std::size_t>(-1);

    std::int8_t literalValue(Lit literal) const
    {
        const std::int8_t value = assignment_[variableOf(literal)];
        if (value < 0) return -1;
        return isNegated(literal) ? static_cast<std::int8_t>(1 - value) : value;
    }

    int decisionLevel() const { return static_cast<int>(trailLimits_.size()); }

    void enqueue(Lit literal, std::size_t reason);
    std::size_t propagate();
    void analyze(std::size_t conflict, std::vector<Lit>& learnt, int& backtrackLevel);
    void cancelUntil(int level);
    Lit pickBranchLiteral();
    void bump(int variable);
    void decayActivity();
    void heapInsert(int variable);
    void heapUp(int position);
    void heapDown(int position);
    int heapPop();
};

} // namespace fatag::sat
