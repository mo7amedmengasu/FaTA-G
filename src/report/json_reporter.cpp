#include "json_reporter.hpp"
#include "coverage_analyzer.hpp"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <ostream>
#include <sstream>
namespace fatag {
namespace {
std::string quote(const std::string& text)
{
    std::ostringstream out; out << '"';
    for (unsigned char ch : text) {
        switch (ch) {
        case '"': out << "\\\""; break;
        case '\\': out << "\\\\"; break;
        case '\n': out << "\\n"; break;
        case '\r': out << "\\r"; break;
        case '\t': out << "\\t"; break;
        default:
            if (ch < 32) out << "\\u" << std::hex << std::setw(4) << std::setfill('0')
                             << unsigned(ch) << std::dec;
            else out << ch;
        }
    }
    out << '"'; return out.str();
}
std::string identifier(char prefix, std::size_t index)
{ std::ostringstream out; out << prefix << std::setfill('0') << std::setw(3) << index + 1; return out.str(); }
void percentage(std::ostream& out, std::optional<double> value)
{ if (value) out << std::fixed << std::setprecision(2) <<
    std::floor(*value * 100.0 + 0.5) / 100.0; else out << "null"; }
}
void JsonReporter::write(std::ostream& out, const ReportData& data)
{
    const Circuit& circuit = *data.circuit;
    const ATPGRunResult& run = *data.run;
    const CoverageData& c = data.coverage;
    out << "{\n  \"circuit\": {\"netlist\": " << quote(data.netlist)
        << ", \"date\": " << quote(data.date)
        << ", \"primary_inputs\": " << circuit.primaryInputs.size()
        << ", \"primary_outputs\": " << circuit.primaryOutputs.size()
        << ", \"gates\": " << circuit.gates.size()
        << ", \"nets\": " << circuit.nets.size()
        << ", \"lines\": " << data.lines << ", \"levels_max_depth\": " << circuit.depth
        << ", \"gate_types\": {";
    const GateType types[] = {GateType::AND, GateType::OR, GateType::NOT, GateType::NAND,
                              GateType::NOR, GateType::XOR, GateType::XNOR, GateType::BUFF};
    for (std::size_t i = 0; i < 8; ++i) {
        if (i) out << ", ";
        out << quote(CoverageAnalyzer::gateName(types[i])) << ": " << data.gateCounts[i];
    }
    out << "}},\n  \"faults\": {\"uncollapsed\": " << run.uncollapsedFaults.size()
        << ", \"uncollapsed_sa0\": " << data.uncollapsedSA0
        << ", \"uncollapsed_sa1\": " << run.uncollapsedFaults.size() - data.uncollapsedSA0
        << ", \"collapsed\": " << run.evaluatedFaults.size()
        << ", \"collapsed_sa0\": " << data.evaluatedSA0
        << ", \"collapsed_sa1\": " << run.evaluatedFaults.size() - data.evaluatedSA0
        << ", \"collapsing_method\": " << quote(data.config.collapseNone ? "none" :
            data.config.collapse == CollapseMode::Equivalence ? "equivalence" :
            data.config.collapse == CollapseMode::Dominance ? "dominance" : "both")
        << ", \"evaluated_list\": " << quote(data.config.collapseNone ? "uncollapsed" : "collapsed")
        << "},\n  \"atpg\": {\"algorithm\": " << quote(data.faultsimOnly ? "fault simulation" :
            data.config.algorithm == ATPGAlgorithm::PODEM ? "PODEM" :
            data.config.algorithm == ATPGAlgorithm::FAN ? "FAN" :
               data.config.algorithm == ATPGAlgorithm::SAT ? "SAT" : "D-algorithm")
        << ", \"seed\": " << data.config.seed
        << ", \"fault_order\": " << quote(data.config.faultOrder == FaultOrder::Automatic ?
            "auto" : data.config.faultOrder == FaultOrder::OutputFirst ?
            "output-first" : "original")
        << ", \"backtrack_limit\": " << data.config.backtrackLimit
        << ", \"time_limit_seconds\": " << data.config.timeLimitSeconds
        << ", \"patterns_before_compaction\": " << run.patternsBeforeCompaction
        << ", \"patterns_after_compaction\": " << run.vectors.size()
        << ", \"detected\": " << c.detected << ", \"undetectable\": " << c.undetectable
        << ", \"aborted\": " << c.aborted << ", \"cpu_seconds\": " << run.cpuSeconds
        << ", \"decisions\": " << run.decisions << ", \"backtracks\": " << run.backtracks
        << ", \"budget_exhausted\": " << (run.budgetExhausted ? "true" : "false")
        << "},\n  \"coverage\": {\"fc\": "; percentage(out, c.fc);
    out << ", \"tc\": "; percentage(out, c.tc);
    out << ", \"ae\": "; percentage(out, c.ae);
    out << ", \"sa0\": "; percentage(out, c.sa0);
    out << ", \"sa1\": "; percentage(out, c.sa1);
    out << ", \"by_driver_type\": {";
    bool first = true;
    for (const auto& item : c.byDriver) {
        if (!first) out << ", "; first = false;
        out << quote(item.first) << ": {\"detected\": " << item.second.detected
            << ", \"total\": " << item.second.total << ", \"percent\": ";
        percentage(out, CoverageAnalyzer::percent(item.second.detected, item.second.total)); out << '}';
    }
    out << "}, \"by_level\": {"; first = true;
    for (const auto& item : c.byLevel) {
        if (!first) out << ", "; first = false;
        out << quote("L" + std::to_string(item.first)) << ": {\"detected\": "
            << item.second.detected << ", \"total\": " << item.second.total
            << ", \"percent\": ";
        percentage(out, CoverageAnalyzer::percent(item.second.detected, item.second.total)); out << '}';
    }
    out << "}},\n  \"detection_table\": [";
    for (std::size_t f = 0; f < run.evaluatedFaults.size(); ++f) {
        if (f) out << ',';
        const Fault& fault = run.evaluatedFaults[f];
        out << "\n    {\"fault_id\": " << quote(identifier('F', f))
            << ", \"line\": " << quote(CoverageAnalyzer::faultLine(circuit, fault))
            << ", \"type\": " << quote(fault.value == StuckAt::Zero ? "SA0" : "SA1")
            << ", \"status\": " << quote(run.status[f] == FaultStatus::Detected ? "Detected" :
                run.status[f] == FaultStatus::Undetectable ? "Undetectable" : "Aborted")
            << ", \"detecting_vectors\": [";
        bool firstVector = true;
        for (std::size_t v = 0; v < run.vectors.size(); ++v) {
            const auto& row = run.simulation.detectedByPattern[v];
            if (!std::binary_search(row.begin(), row.end(), f)) continue;
            if (!firstVector) out << ", "; firstVector = false;
            out << quote(identifier('v', v));
            if (data.config.faultDropping) break;
        }
        out << "], \"search\": ";
        const auto& search = run.faultResults.at(f);
        {
            out << "{\"attempted\": " << (search.attempted ? "true" : "false")
                << ", \"status\": " << quote(search.status == FaultStatus::Detected ?
                "Detected" : search.status == FaultStatus::Undetectable ? "Undetectable" : "Aborted")
                << ", \"decisions\": " << search.decisions
                << ", \"backtracks\": " << search.backtracks
                << ", \"sat_conflicts\": " << search.satConflicts
                << ", \"termination_reason\": " << quote(search.reason)
                << ", \"frontier_choice_counts\": [";
            bool firstChoice = true;
            for (const auto& item : search.frontierChoiceCounts) {
                if (!firstChoice) out << ", "; firstChoice = false;
                out << "{\"frontier\": " << quote(std::string(1, item.first.first))
                    << ", \"gate\": " << quote(item.first.second)
                    << ", \"choices\": " << item.second << '}';
            }
            out << "], \"trace_truncated\": " << (search.traceTruncated ? "true" : "false")
                << ", \"frontier_trace\": [";
            firstChoice = true;
            for (const auto& choice : search.frontierTrace) {
                if (!firstChoice) out << ", "; firstChoice = false;
                out << "{\"frontier\": " << quote(std::string(1, choice.kind))
                    << ", \"gate\": " << quote(choice.gate)
                    << ", \"good_cover\": " << quote(choice.goodCover)
                    << ", \"faulty_cover\": " << quote(choice.faultyCover)
                    << ", \"backtracks_before\": " << choice.backtracksBefore << '}';
            }
            out << "]}";
        }
        out << '}';
    }
    out << "\n  ],\n  \"vectors\": [";
    for (std::size_t v = 0; v < run.vectors.size(); ++v) {
        if (v) out << ", ";
        out << "{\"id\": " << quote(identifier('v', v))
            << ", \"bits\": " << quote(run.vectors[v].bits) << '}';
    }
    out << "]\n}\n";
}
} // namespace fatag
