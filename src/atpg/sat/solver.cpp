#include "solver.hpp"

#include <algorithm>
#include <cmath>

namespace fatag::sat {
namespace {

// Luby's restart sequence: 1 1 2 1 1 2 4 ...
std::size_t luby(std::size_t index)
{
    std::size_t size = 1, sequence = 0;
    while (size < index + 1) { ++sequence; size = 2 * size + 1; }
    while (size != index + 1) {
        size = (size - 1) / 2;
        --sequence;
        index %= size;
    }
    return std::size_t{1} << sequence;
}

} // namespace

int Solver::newVariable()
{
    const int variable = static_cast<int>(assignment_.size());
    assignment_.push_back(-1);
    savedPhase_.push_back(0);
    reason_.push_back(noReason);
    level_.push_back(0);
    seen_.push_back(0);
    activity_.push_back(0.0);
    heapPosition_.push_back(-1);
    watches_.emplace_back();
    watches_.emplace_back();
    heapInsert(variable);
    return variable;
}

bool Solver::addClause(std::vector<Lit> literals)
{
    if (unsatisfiable_) return false;
    std::sort(literals.begin(), literals.end());
    literals.erase(std::unique(literals.begin(), literals.end()), literals.end());
    // A clause holding both polarities of a variable is always satisfied.
    for (std::size_t i = 1; i < literals.size(); ++i)
        if (literals[i] == negate(literals[i - 1])) return true;

    std::vector<Lit> kept;
    kept.reserve(literals.size());
    for (Lit literal : literals) {
        const std::int8_t value = level_[variableOf(literal)] == 0 &&
            assignment_[variableOf(literal)] >= 0 ? literalValue(literal) : -1;
        if (value == 1) return true; // Already satisfied at the root.
        if (value == 0) continue;    // Falsified at the root; drop it.
        kept.push_back(literal);
    }

    if (kept.empty()) { unsatisfiable_ = true; return false; }
    if (kept.size() == 1) {
        if (literalValue(kept[0]) == 0) { unsatisfiable_ = true; return false; }
        if (literalValue(kept[0]) < 0) {
            enqueue(kept[0], noReason);
            if (propagate() != noReason) { unsatisfiable_ = true; return false; }
        }
        return true;
    }

    const std::size_t index = clauses_.size();
    clauses_.push_back(std::move(kept));
    watches_[clauses_[index][0]].push_back({index, clauses_[index][1]});
    watches_[clauses_[index][1]].push_back({index, clauses_[index][0]});
    return true;
}

void Solver::enqueue(Lit literal, std::size_t reason)
{
    const int variable = variableOf(literal);
    assignment_[variable] = isNegated(literal) ? 0 : 1;
    savedPhase_[variable] = assignment_[variable];
    reason_[variable] = reason;
    level_[variable] = decisionLevel();
    trail_.push_back(literal);
}

// Returns the index of a falsified clause, or noReason when propagation closes
// without conflict.
std::size_t Solver::propagate()
{
    while (propagateHead_ < trail_.size()) {
        const Lit assigned = trail_[propagateHead_++];
        // Clauses watching the negation of a newly true literal may have become
        // unit or falsified.
        const Lit falsified = negate(assigned);
        auto& watchers = watches_[falsified];
        std::size_t keep = 0;
        for (std::size_t i = 0; i < watchers.size(); ++i) {
            if (literalValue(watchers[i].blocker) == 1) {
                watchers[keep++] = watchers[i];
                continue;
            }
            const std::size_t index = watchers[i].clause;
            std::vector<Lit>& clause = clauses_[index];
            if (clause[0] == falsified) std::swap(clause[0], clause[1]);
            if (literalValue(clause[0]) == 1) {
                watchers[keep++] = {index, clause[0]};
                continue;
            }
            bool relocated = false;
            for (std::size_t k = 2; k < clause.size(); ++k) {
                if (literalValue(clause[k]) != 0) {
                    std::swap(clause[1], clause[k]);
                    watches_[clause[1]].push_back({index, clause[0]});
                    relocated = true;
                    break;
                }
            }
            if (relocated) continue;
            watchers[keep++] = {index, clause[0]};
            if (literalValue(clause[0]) == 0) {
                // Conflict: preserve the remaining watchers before returning.
                for (std::size_t rest = i + 1; rest < watchers.size(); ++rest)
                    watchers[keep++] = watchers[rest];
                watchers.resize(keep);
                propagateHead_ = trail_.size();
                return index;
            }
            enqueue(clause[0], index);
        }
        watchers.resize(keep);
    }
    return noReason;
}

void Solver::analyze(std::size_t conflict, std::vector<Lit>& learnt, int& backtrackLevel)
{
    learnt.assign(1, 0); // Slot 0 holds the asserting literal.
    int counter = 0;
    Lit pivot = -1;
    std::size_t index = trail_.size();

    do {
        const std::vector<Lit>& clause = clauses_[conflict];
        for (std::size_t j = pivot == -1 ? 0 : 1; j < clause.size(); ++j) {
            const Lit literal = clause[j];
            const int variable = variableOf(literal);
            if (seen_[variable] || level_[variable] == 0) continue;
            seen_[variable] = 1;
            bump(variable);
            if (level_[variable] >= decisionLevel()) ++counter;
            else learnt.push_back(literal);
        }
        while (index > 0 && !seen_[variableOf(trail_[index - 1])]) --index;
        pivot = trail_[--index];
        conflict = reason_[variableOf(pivot)];
        seen_[variableOf(pivot)] = 0;
        --counter;
    } while (counter > 0);

    learnt[0] = negate(pivot);

    if (learnt.size() == 1) {
        backtrackLevel = 0;
    } else {
        std::size_t best = 1;
        for (std::size_t i = 2; i < learnt.size(); ++i)
            if (level_[variableOf(learnt[i])] > level_[variableOf(learnt[best])]) best = i;
        std::swap(learnt[1], learnt[best]);
        backtrackLevel = level_[variableOf(learnt[1])];
    }
    for (Lit literal : learnt) seen_[variableOf(literal)] = 0;
}

void Solver::cancelUntil(int level)
{
    if (decisionLevel() <= level) return;
    const std::size_t limit = trailLimits_[level];
    for (std::size_t i = trail_.size(); i-- > limit;) {
        const int variable = variableOf(trail_[i]);
        assignment_[variable] = -1;
        reason_[variable] = noReason;
        if (heapPosition_[variable] < 0) heapInsert(variable);
    }
    trail_.resize(limit);
    trailLimits_.resize(level);
    propagateHead_ = limit;
}

Lit Solver::pickBranchLiteral()
{
    while (true) {
        const int variable = heapPop();
        if (variable < 0) return -1;
        if (assignment_[variable] >= 0) continue;
        return makeLit(variable, savedPhase_[variable] == 0);
    }
}

void Solver::bump(int variable)
{
    activity_[variable] += activityIncrement_;
    if (activity_[variable] > 1e100) {
        for (double& value : activity_) value *= 1e-100;
        activityIncrement_ *= 1e-100;
    }
    if (heapPosition_[variable] >= 0) heapUp(heapPosition_[variable]);
}

void Solver::decayActivity() { activityIncrement_ /= 0.95; }

void Solver::heapInsert(int variable)
{
    heapPosition_[variable] = static_cast<int>(heap_.size());
    heap_.push_back(variable);
    heapUp(heapPosition_[variable]);
}

void Solver::heapUp(int position)
{
    const int variable = heap_[position];
    while (position > 0) {
        const int parent = (position - 1) / 2;
        if (activity_[heap_[parent]] >= activity_[variable]) break;
        heap_[position] = heap_[parent];
        heapPosition_[heap_[position]] = position;
        position = parent;
    }
    heap_[position] = variable;
    heapPosition_[variable] = position;
}

void Solver::heapDown(int position)
{
    const int variable = heap_[position];
    const int size = static_cast<int>(heap_.size());
    while (true) {
        int child = 2 * position + 1;
        if (child >= size) break;
        if (child + 1 < size && activity_[heap_[child + 1]] > activity_[heap_[child]]) ++child;
        if (activity_[heap_[child]] <= activity_[variable]) break;
        heap_[position] = heap_[child];
        heapPosition_[heap_[position]] = position;
        position = child;
    }
    heap_[position] = variable;
    heapPosition_[variable] = position;
}

int Solver::heapPop()
{
    if (heap_.empty()) return -1;
    const int top = heap_.front();
    heapPosition_[top] = -1;
    heap_.front() = heap_.back();
    heap_.pop_back();
    if (!heap_.empty()) {
        heapPosition_[heap_.front()] = 0;
        heapDown(0);
    }
    return top;
}

Outcome Solver::solve(std::size_t conflictBudget)
{
    if (unsatisfiable_) return Outcome::Unsatisfiable;
    if (propagate() != noReason) { unsatisfiable_ = true; return Outcome::Unsatisfiable; }

    std::vector<Lit> learnt;
    std::size_t restart = 0;
    std::size_t spent = 0;

    while (true) {
        const std::size_t limit = 100 * luby(restart++);
        std::size_t sinceRestart = 0;
        while (true) {
            const std::size_t conflict = propagate();
            if (conflict != noReason) {
                ++conflicts_; ++spent; ++sinceRestart;
                if (decisionLevel() == 0) { unsatisfiable_ = true; return Outcome::Unsatisfiable; }
                int backtrackLevel = 0;
                analyze(conflict, learnt, backtrackLevel);
                cancelUntil(backtrackLevel);
                if (learnt.size() == 1) {
                    enqueue(learnt[0], noReason);
                } else {
                    const std::size_t index = clauses_.size();
                    clauses_.push_back(learnt);
                    watches_[clauses_[index][0]].push_back({index, clauses_[index][1]});
                    watches_[clauses_[index][1]].push_back({index, clauses_[index][0]});
                    enqueue(clauses_[index][0], index);
                }
                decayActivity();
                if (conflictBudget && spent >= conflictBudget) {
                    cancelUntil(0);
                    return Outcome::Budget;
                }
                if (sinceRestart >= limit) { cancelUntil(0); break; }
                continue;
            }
            const Lit decision = pickBranchLiteral();
            if (decision < 0) return Outcome::Satisfiable;
            trailLimits_.push_back(trail_.size());
            enqueue(decision, noReason);
        }
    }
}

} // namespace fatag::sat
