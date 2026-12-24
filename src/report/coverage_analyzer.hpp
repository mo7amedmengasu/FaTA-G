#pragma once
#include "report_data.hpp"
namespace fatag {
class CoverageAnalyzer {
public:
    static CoverageData analyze(const Circuit&, const ATPGRunResult&);
    static std::optional<double> percent(std::size_t numerator, std::size_t denominator);
    static std::string format(std::optional<double> value);
    static std::string gateName(GateType type);
    static std::string faultLine(const Circuit&, const Fault&);
};
} // namespace fatag
