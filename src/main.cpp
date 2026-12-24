#include "atpg/atpg_engine.hpp"
#include "circuit/circuit_builder.hpp"
#include "diagnostics/errors.hpp"
#include "parser/parser.hpp"
#include "report/coverage_analyzer.hpp"
#include "report/json_reporter.hpp"
#include "report/text_reporter.hpp"
#include "simulator/logic_simulator.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace {
struct Options {
    std::string netlist, vectors, text, json, legacyVector;
    fatag::ATPGRunConfig config;
    bool faultsim = false;
};
template <typename T> T number(const std::string& raw)
{
    if (raw.empty() || raw[0] == '-') throw std::invalid_argument("invalid number: " + raw);
    std::size_t used = 0;
    if constexpr (std::is_same<T, double>::value) {
        double value = std::stod(raw, &used);
        if (used != raw.size() || !std::isfinite(value)) throw std::invalid_argument("invalid number");
        return value;
    } else {
        auto value = std::stoull(raw, &used);
        if (used != raw.size() || value > std::numeric_limits<T>::max())
            throw std::invalid_argument("invalid number");
        return static_cast<T>(value);
    }
}
Options parseOptions(int argc, char* argv[])
{
    if (argc < 2) throw std::invalid_argument("usage: fata-g <netlist.bench> [options]");
    Options o;
    o.netlist = argv[1]; o.text = o.netlist + ".report.txt"; o.json = o.netlist + ".report.json";
    if (argc == 3 && argv[2][0] != '-') { o.legacyVector = argv[2]; return o; }
    for (int i = 2; i < argc; ++i) {
        std::string key = argv[i];
        if (key == "--no-drop") { o.config.faultDropping = false; continue; }
        if (++i >= argc) throw std::invalid_argument("missing value for " + key);
        std::string value = argv[i];
        if (key == "--mode") {
            if (value == "faultsim") o.faultsim = true;
            else if (value == "atpg") o.faultsim = false;
            else throw std::invalid_argument("invalid mode");
        } else if (key == "--vectors") o.vectors = value;
        else if (key == "--out") o.text = value;
        else if (key == "--json") o.json = value;
        else if (key == "--collapse") {
            o.config.collapseNone = value == "none";
            if (value == "equiv") o.config.collapse = fatag::CollapseMode::Equivalence;
            else if (value == "dominance") o.config.collapse = fatag::CollapseMode::Dominance;
            else if (value == "both") o.config.collapse = fatag::CollapseMode::Both;
            else if (value != "none") throw std::invalid_argument("invalid collapse mode");
        } else if (key == "--fill") {
            if (value == "random") o.config.fill = fatag::FillMode::Random;
            else if (value == "zero") o.config.fill = fatag::FillMode::Zero;
            else throw std::invalid_argument("invalid fill mode");
        } else if (key == "--fault-order") {
            if (value == "auto") o.config.faultOrder = fatag::FaultOrder::Automatic;
            else if (value == "original") o.config.faultOrder = fatag::FaultOrder::Original;
            else if (value == "output-first") o.config.faultOrder = fatag::FaultOrder::OutputFirst;
            else throw std::invalid_argument("invalid fault order");
        } else if (key == "--algorithm") {
            if (value == "podem") o.config.algorithm = fatag::ATPGAlgorithm::PODEM;
            else if (value == "d") o.config.algorithm = fatag::ATPGAlgorithm::DAlgorithm;
            else if (value == "fan") o.config.algorithm = fatag::ATPGAlgorithm::FAN;
            else if (value == "sat") o.config.algorithm = fatag::ATPGAlgorithm::SAT;
            else throw std::invalid_argument("invalid algorithm");
        } else if (key == "--sat-fallback") {
            if (value == "on") o.config.satFallback = true;
            else if (value == "off") o.config.satFallback = false;
            else throw std::invalid_argument("invalid sat-fallback mode");
        } else if (key == "--sim-algorithm") {
            if (value == "serial") o.config.simulation = fatag::SimulationMode::Serial;
            else if (value == "ppsf") o.config.simulation = fatag::SimulationMode::PPSF;
            else if (value == "sppf") o.config.simulation = fatag::SimulationMode::SPPF;
            else throw std::invalid_argument("invalid simulation algorithm");
        } else if (key == "--seed") o.config.seed = number<std::uint32_t>(value);
        else if (key == "--backtrack-limit") o.config.backtrackLimit = number<std::size_t>(value);
        else if (key == "--time-limit") o.config.timeLimitSeconds = number<double>(value);
        else throw std::invalid_argument("unknown option " + key);
    }
    if (o.faultsim && o.vectors.empty()) throw std::invalid_argument("faultsim requires --vectors");
    if (o.text == o.json) throw std::invalid_argument("report paths must differ");
    return o;
}
std::vector<fatag::TestPattern> readVectors(const std::string& path, std::size_t width)
{
    if (path.empty()) return {};
    std::ifstream file(path);
    if (!file) throw std::runtime_error("cannot open vectors " + path);
    std::vector<fatag::TestPattern> result;
    std::string line;
    while (std::getline(file, line)) {
        line.erase(std::find(line.begin(), line.end(), '#'), line.end());
        std::string bits;
        for (unsigned char c : line) if (!std::isspace(c)) bits += char(c);
        if (bits.empty() || bits == "END") continue;
        if (bits.size() != width || std::any_of(bits.begin(), bits.end(), [](char c) {
            return c != '0' && c != '1' && c != 'x' && c != 'X';
        })) throw std::invalid_argument("invalid vector in " + path);
        result.push_back({bits});
    }
    if (!file.eof()) throw std::runtime_error("failed reading vectors");
    return result;
}
void writeFile(const std::string& path, const std::string& contents)
{
    std::ofstream out(path, std::ios::binary);
    if (!out) throw std::runtime_error("cannot create " + path);
    out << contents; out.close();
    if (!out) throw std::runtime_error("cannot write " + path);
}
} // namespace

int main(int argc, char* argv[])
{
    try {
        const Options o = parseOptions(argc, argv);
        std::ifstream input(o.netlist, std::ios::binary);
        if (!input) throw std::runtime_error("cannot open netlist " + o.netlist);
        const fatag::Circuit circuit = fatag::CircuitBuilder::build(fatag::parseNetlist(input));
        if (!o.legacyVector.empty()) {
            std::cout << fatag::LogicSimulator::evaluate(circuit, o.legacyVector) << '\n';
            return 0;
        }
        auto seeds = readVectors(o.vectors, circuit.primaryInputs.size());
        auto result = fatag::ATPGEngine::run(circuit, o.config, seeds, o.faultsim);
        std::time_t current = std::time(nullptr);
        std::ostringstream date;
        date << std::put_time(std::localtime(&current), "%Y-%m-%d %H:%M");
        fatag::ReportData report{&circuit, &result, o.config,
            fatag::CoverageAnalyzer::analyze(circuit, result), o.netlist, date.str(), o.faultsim};
        report.lines = circuit.nets.size();
        for (const auto& net : circuit.nets)
            if (net.fanoutCount() > 1) report.lines += net.fanoutCount();
        const fatag::GateType gateOrder[] = {fatag::GateType::AND, fatag::GateType::OR,
            fatag::GateType::NOT, fatag::GateType::NAND, fatag::GateType::NOR,
            fatag::GateType::XOR, fatag::GateType::XNOR, fatag::GateType::BUFF};
        for (const auto& gate : circuit.gates)
            for (std::size_t i = 0; i < 8; ++i)
                report.gateCounts[i] += gate.type == gateOrder[i];
        for (const auto& fault : result.uncollapsedFaults)
            report.uncollapsedSA0 += fault.value == fatag::StuckAt::Zero;
        for (const auto& fault : result.evaluatedFaults)
            report.evaluatedSA0 += fault.value == fatag::StuckAt::Zero;
        std::ostringstream text, json;
        fatag::TextReporter::write(text, report);
        fatag::JsonReporter::write(json, report);
        const std::string textTemp = o.text + ".tmp", jsonTemp = o.json + ".tmp";
        try {
            writeFile(textTemp, text.str()); writeFile(jsonTemp, json.str());
            if (std::rename(textTemp.c_str(), o.text.c_str()) ||
                std::rename(jsonTemp.c_str(), o.json.c_str()))
                throw std::runtime_error("cannot install reports");
        } catch (...) {
            std::remove(textTemp.c_str()); std::remove(jsonTemp.c_str()); throw;
        }
        if (result.budgetExhausted)
            std::cerr << "WARNING: the run stopped on the time budget, not the backtrack "
                         "limit; fault counts are not reproducible across machines\n";
        std::cout << "Reports: " << o.text << ", " << o.json << '\n';
        return 0;
    } catch (const fatag::ParseError& error) {
        std::cerr << error.what() << '\n';
        const auto code = error.code;
        // 2 is a syntax error: the line itself could not be read as valid BENCH.
        // 3 is a semantic error, which includes a construct that parses but the
        // combinational tool cannot represent (E10).
        return code == fatag::ErrorCode::UnknownGate || code == fatag::ErrorCode::MalformedLine ||
               code == fatag::ErrorCode::WrongInputCount ? 2 : 3;
    } catch (const std::exception& error) {
        std::cerr << "ERROR E00 line 0: " << error.what() << '\n'; return 1;
    }
}
