#include "text_reporter.hpp"
#include "coverage_analyzer.hpp"
#include <algorithm>
#include <iomanip>
#include <ostream>
#include <sstream>
namespace fatag {
namespace {
std::string id(char prefix, std::size_t index)
{ std::ostringstream out; out << prefix << std::setfill('0') << std::setw(3) << index + 1; return out.str(); }
std::string collapseName(const ATPGRunConfig& config)
{
    if (config.collapseNone) return "none";
    switch (config.collapse) {
    case CollapseMode::Equivalence: return "equivalence";
    case CollapseMode::Dominance: return "dominance";
    case CollapseMode::Both: return "both";
    }
    return "unknown";
}
}
void TextReporter::write(std::ostream& out, const ReportData& data)
{
    const auto& circuit = *data.circuit;
    const auto& run = *data.run;
    const auto& coverage = data.coverage;
    const GateType order[] = {GateType::AND, GateType::OR, GateType::NOT, GateType::NAND,
                              GateType::NOR, GateType::XOR, GateType::XNOR, GateType::BUFF};
    out << "=====================================================\n"
           "  FaTA-G Fault Analysis Report\n"
           "  Netlist : " << data.netlist << "\n  Date    : " << data.date << "\n"
           "=====================================================\n\n"
           "1. CIRCUIT STATISTICS\n"
           "  Primary inputs : " << circuit.primaryInputs.size() << "\n"
           "  Primary outputs : " << circuit.primaryOutputs.size() << "\n"
           "  Gates : " << circuit.gates.size() << "\n  Gate types : ";
    for (std::size_t i = 0; i < 8; ++i) {
        if (i) out << ' ';
        out << CoverageAnalyzer::gateName(order[i]) << ':' << data.gateCounts[i];
    }
    out << "\n  Nets : " << circuit.nets.size() << "\n  Lines : " << data.lines
        << "\n  Levels (max depth) : " << circuit.depth << "\n\n"
           "2. FAULT LIST\n"
           "  Uncollapsed faults : " << run.uncollapsedFaults.size() << "\n"
           "  Uncollapsed SA0 : " << data.uncollapsedSA0 << "\n"
           "  Uncollapsed SA1 : " << run.uncollapsedFaults.size() - data.uncollapsedSA0 << "\n"
           "  Collapsing method : " << collapseName(data.config) << "\n"
           "  Collapsed faults : " << run.evaluatedFaults.size() << "\n"
           "  Collapsed SA0 : " << data.evaluatedSA0 << "\n"
           "  Collapsed SA1 : " << run.evaluatedFaults.size() - data.evaluatedSA0 << "\n"
           "  Evaluated list : " << (data.config.collapseNone ? "uncollapsed" : "collapsed") << "\n\n"
           "3. TEST PATTERN GENERATION\n"
           "  Algorithm : " << (data.faultsimOnly ? "fault simulation" :
               data.config.algorithm == ATPGAlgorithm::PODEM ? "PODEM" :
               data.config.algorithm == ATPGAlgorithm::FAN ? "FAN" : "D-algorithm") << "\n"
           "  Seed : " << data.config.seed << "\n"
           "  Fault order : " << (data.config.faultOrder == FaultOrder::Automatic ?
               "auto" : data.config.faultOrder == FaultOrder::OutputFirst ?
               "output-first" : "original") << "\n"
           "  Backtrack limit : " << data.config.backtrackLimit << "\n"
           "  Time limit (s) : " << data.config.timeLimitSeconds << "\n"
           "  Patterns (before compaction) : " << run.patternsBeforeCompaction << "\n"
           "  Patterns (after compaction) : " << run.vectors.size() << "\n"
           "  Faults detected : " << coverage.detected << "\n"
           "  Undetectable : " << coverage.undetectable << "\n"
           "  Aborted : " << coverage.aborted << "\n"
           "  CPU time (s) : " << std::fixed << std::setprecision(2) << run.cpuSeconds << "\n\n"
           "4. FAULT COVERAGE ANALYSIS\n"
           "  Fault coverage (FC) : " << CoverageAnalyzer::format(coverage.fc) << "\n"
           "  Test coverage (TC) : " << CoverageAnalyzer::format(coverage.tc) << "\n"
           "  ATPG effectiveness (AE) : " << CoverageAnalyzer::format(coverage.ae) << "\n"
           "  SA0 fault coverage : " << CoverageAnalyzer::format(coverage.sa0) << "\n"
           "  SA1 fault coverage : " << CoverageAnalyzer::format(coverage.sa1) << "\n"
           "  Coverage by driver type : ";
    bool first = true;
    const std::string types[] = {"INPUT", "AND", "OR", "NOT", "NAND", "NOR", "XOR", "XNOR", "BUFF"};
    for (const auto& type : types) {
        const auto found = coverage.byDriver.find(type);
        if (found == coverage.byDriver.end()) continue;
        if (!first) out << ' ';
        first = false;
        out << type << ':' << CoverageAnalyzer::format(CoverageAnalyzer::percent(
            found->second.detected, found->second.total));
    }
    out << "\n  Coverage by level : ";
    first = true;
    for (const auto& item : coverage.byLevel) {
        if (!first) out << ' ';
        first = false;
        out << 'L' << item.first << ':' << CoverageAnalyzer::format(
            CoverageAnalyzer::percent(item.second.detected, item.second.total));
    }
    out << "\n\n5. DETECTION TABLE (first detecting vector; optional)\n"
           "  Fault id | Line | Type | Detecting vector(s)\n";
    for (std::size_t fault = 0; fault < run.evaluatedFaults.size(); ++fault) {
        const Fault& item = run.evaluatedFaults[fault];
        out << "  " << id('F', fault) << " | " << CoverageAnalyzer::faultLine(circuit, item)
            << " | SA" << (item.value == StuckAt::Zero ? '0' : '1') << " |";
        for (std::size_t vector = 0; vector < run.vectors.size(); ++vector) {
            const auto& row = run.simulation.detectedByPattern[vector];
            if (std::binary_search(row.begin(), row.end(), fault)) {
                out << ' ' << id('v', vector);
                if (data.config.faultDropping) break;
            }
        }
        out << '\n';
    }
    out << "\nAPPENDIX A: TEST VECTORS\n";
    for (std::size_t i = 0; i < run.vectors.size(); ++i)
        out << "  " << id('v', i) << ' ' << run.vectors[i].bits << '\n';
    out << "\nAPPENDIX B: ATPG SEARCH DIAGNOSTICS\n";
    for (std::size_t i = 0; i < run.status.size(); ++i) {
        if (run.status[i] != FaultStatus::Aborted) continue;
        const auto& search = run.faultResults.at(i);
        out << "  " << id('F', i) << " | backtracks " << search.backtracks
            << " | decisions " << search.decisions << " | "
            << search.reason << '\n';
        for (const auto& item : search.frontierChoiceCounts)
            out << "    " << item.first.first << "-frontier " << item.first.second
                << " : " << item.second << " choices\n";
        const std::size_t start = search.frontierTrace.size() > 32 ?
            search.frontierTrace.size() - 32 : 0;
        for (std::size_t step = start; step < search.frontierTrace.size(); ++step) {
            const auto& choice = search.frontierTrace[step];
            out << "    recent " << choice.kind << "-frontier " << choice.gate
                << " good " << choice.goodCover << " faulty " << choice.faultyCover
                << " after " << choice.backtracksBefore << " backtracks\n";
        }
    }
}
} // namespace fatag
