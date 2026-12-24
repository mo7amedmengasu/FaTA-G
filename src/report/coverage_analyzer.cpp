#include "coverage_analyzer.hpp"
#include <cmath>
#include <iomanip>
#include <sstream>
#include <stdexcept>
namespace fatag {
std::string CoverageAnalyzer::gateName(GateType type)
{
    switch (type) {
    case GateType::AND: return "AND"; case GateType::OR: return "OR";
    case GateType::NOT: return "NOT"; case GateType::NAND: return "NAND";
    case GateType::NOR: return "NOR"; case GateType::XOR: return "XOR";
    case GateType::XNOR: return "XNOR"; case GateType::BUFF: return "BUFF";
    }
    throw std::logic_error("unknown gate type");
}
std::optional<double> CoverageAnalyzer::percent(std::size_t n, std::size_t d)
{ return d ? std::optional<double>(100.0 * double(n) / double(d)) : std::nullopt; }
std::string CoverageAnalyzer::format(std::optional<double> value)
{
    if (!value) return "N/A";
    std::ostringstream out;
    out << std::fixed << std::setprecision(2) << std::floor(*value * 100.0 + 0.5) / 100.0 << '%';
    return out.str();
}
std::string CoverageAnalyzer::faultLine(const Circuit& circuit, const Fault& fault)
{
    if (const auto* site = std::get_if<NetStem>(&fault.site)) return circuit.nets.at(site->net).name;
    if (const auto* site = std::get_if<GateInputBranch>(&fault.site))
        return circuit.nets.at(site->net).name + "->" +
               circuit.nets.at(circuit.gates.at(site->sink.gate).output).name + "[" +
               std::to_string(site->sink.pin) + "]";
    return circuit.nets.at(std::get<PrimaryOutputBranch>(fault.site).net).name + "->PO";
}
CoverageData CoverageAnalyzer::analyze(const Circuit& circuit, const ATPGRunResult& run)
{
    CoverageData data;
    if (run.status.size() != run.evaluatedFaults.size())
        throw std::invalid_argument("fault status table has incorrect size");
    std::size_t saTotal[2] = {}, saDetected[2] = {};
    for (std::size_t i = 0; i < run.status.size(); ++i) {
        const Fault& fault = run.evaluatedFaults[i];
        const bool detected = run.status[i] == FaultStatus::Detected;
        if (detected) ++data.detected;
        else if (run.status[i] == FaultStatus::Undetectable) ++data.undetectable;
        else ++data.aborted;
        const std::size_t polarity = fault.value == StuckAt::Zero ? 0 : 1;
        ++saTotal[polarity]; saDetected[polarity] += detected;
        NetId net;
        std::string driver;
        if (const auto* branch = std::get_if<GateInputBranch>(&fault.site)) {
            net = branch->net;
            driver = gateName(circuit.gates.at(branch->sink.gate).type);
        } else {
            net = std::holds_alternative<NetStem>(fault.site) ?
                std::get<NetStem>(fault.site).net : std::get<PrimaryOutputBranch>(fault.site).net;
            const auto gate = circuit.nets.at(net).driver;
            driver = gate ? gateName(circuit.gates.at(*gate).type) : "INPUT";
        }
        auto& byDriver = data.byDriver[driver];
        ++byDriver.total; byDriver.detected += detected;
        auto& byLevel = data.byLevel[circuit.nets.at(net).level];
        ++byLevel.total; byLevel.detected += detected;
    }
    const auto total = run.status.size();
    data.fc = percent(data.detected, total);
    data.tc = percent(data.detected, total - data.undetectable);
    data.ae = percent(data.detected + data.undetectable, total);
    data.sa0 = percent(saDetected[0], saTotal[0]);
    data.sa1 = percent(saDetected[1], saTotal[1]);
    return data;
}
} // namespace fatag
