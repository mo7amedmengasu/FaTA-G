#pragma once

#include "simulator/fault/simulation_result.hpp"
#include <cstddef>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace fatag {

enum class FaultStatus { Detected, Undetectable, Aborted };

struct FrontierChoice {
    char kind = 'D'; // D: propagation; J: justification.
    std::string gate;
    std::string goodCover;
    std::string faultyCover;
    std::size_t backtracksBefore = 0;
};

struct FaultATPGResult {
    FaultStatus status = FaultStatus::Aborted;
    TestPattern cube;
    std::size_t decisions = 0;
    std::size_t backtracks = 0;
    double seconds = 0;
    std::string reason;
    bool attempted = false;
    std::map<std::pair<char, std::string>, std::size_t> frontierChoiceCounts;
    std::vector<FrontierChoice> frontierTrace; // Recent choices, up to 2048, in search order.
    bool traceTruncated = false;
};

} // namespace fatag
