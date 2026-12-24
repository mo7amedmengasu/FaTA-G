#pragma once
#include "atpg/atpg_engine.hpp"
#include <array>
#include <map>
#include <optional>
#include <string>
namespace fatag {
struct CoverageBucket {
    std::size_t total = 0;
    std::size_t detected = 0;
};
struct CoverageData {
    std::size_t detected = 0;
    std::size_t undetectable = 0;
    std::size_t aborted = 0;
    std::optional<double> fc, tc, ae, sa0, sa1;
    std::map<std::string, CoverageBucket> byDriver;
    std::map<std::size_t, CoverageBucket> byLevel;
};
struct ReportData {
    const Circuit* circuit = nullptr;
    const ATPGRunResult* run = nullptr;
    ATPGRunConfig config;
    CoverageData coverage;
    std::string netlist;
    std::string date;
    bool faultsimOnly = false;
    std::array<std::size_t, 8> gateCounts{};
    std::size_t lines = 0;
    std::size_t uncollapsedSA0 = 0;
    std::size_t evaluatedSA0 = 0;
};
} // namespace fatag
