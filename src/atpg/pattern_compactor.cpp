#include "pattern_compactor.hpp"
#include <stdexcept>
namespace fatag {

std::vector<std::size_t> PatternCompactor::keptIndices(const SimulationResult& simulation)
{
    const std::size_t patterns = simulation.detectedByPattern.size();
    std::vector<std::size_t> counts(simulation.totalFaults);
    for (const auto& row : simulation.detectedByPattern)
        for (std::size_t index : row) ++counts.at(index);
    std::vector<bool> keep(patterns, true);
    // Reverse pass: a vector whose every fault is also detected elsewhere is
    // dropped, and its faults lose a detector for the vectors examined after it.
    for (std::size_t i = patterns; i-- > 0;) {
        bool needed = false;
        for (std::size_t fault : simulation.detectedByPattern[i])
            if (counts[fault] == 1) { needed = true; break; }
        if (!needed) {
            keep[i] = false;
            for (std::size_t fault : simulation.detectedByPattern[i]) --counts[fault];
        }
    }
    std::vector<std::size_t> kept;
    for (std::size_t i = 0; i < patterns; ++i)
        if (keep[i]) kept.push_back(i);
    return kept;
}

std::vector<TestPattern> PatternCompactor::compact(const std::vector<TestPattern>& patterns,
                                                   const SimulationResult& simulation)
{
    if (patterns.size() != simulation.detectedByPattern.size())
        throw std::invalid_argument("compaction table and pattern count differ");
    std::vector<TestPattern> result;
    for (std::size_t index : keptIndices(simulation)) result.push_back(patterns[index]);
    return result;
}

} // namespace fatag
