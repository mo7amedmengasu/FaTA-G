#include "pattern_compactor.hpp"
#include <stdexcept>
namespace fatag {
std::vector<TestPattern> PatternCompactor::compact(const std::vector<TestPattern>& patterns,
                                                   const SimulationResult& simulation)
{
    if (patterns.size() != simulation.detectedByPattern.size())
        throw std::invalid_argument("compaction table and pattern count differ");
    std::vector<std::size_t> counts(simulation.totalFaults);
    for (const auto& row : simulation.detectedByPattern)
        for (std::size_t index : row) ++counts.at(index);
    std::vector<bool> keep(patterns.size(), true);
    for (std::size_t i = patterns.size(); i-- > 0;) {
        bool needed = false;
        for (std::size_t fault : simulation.detectedByPattern[i])
            if (counts[fault] == 1) { needed = true; break; }
        if (!needed) {
            keep[i] = false;
            for (std::size_t fault : simulation.detectedByPattern[i]) --counts[fault];
        }
    }
    std::vector<TestPattern> result;
    for (std::size_t i = 0; i < patterns.size(); ++i)
        if (keep[i]) result.push_back(patterns[i]);
    return result;
}
} // namespace fatag
