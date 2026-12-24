#include "circuit/circuit_builder.hpp"
#include "fault/fault_collapser.hpp"
#include "fault/fault_generator.hpp"
#include "parser/parser.hpp"
#include "simulator/fault/fault_simulator.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace fatag;

struct Case {
    const char* circuit;
    std::size_t faultLimit; // Zero means the complete collapsed list.
    std::size_t patternCount;
    bool uncollapsed;
};

const Case cases[] = {
    {"c17", 0, 32, true},
    {"c432", 128, 64, false},
    {"c432", 0, 128, false},
    {"c499", 256, 64, false},
    {"c880", 0, 64, false},
    {"c1908", 512, 32, false},
};

Circuit parseFile(const std::string& path)
{
    std::ifstream input(path);
    if (!input) throw std::runtime_error("could not open " + path);
    return CircuitBuilder::build(parseNetlist(input));
}

std::vector<TestPattern> makePatterns(std::size_t width, std::size_t count)
{
    std::minstd_rand random(1);
    std::vector<TestPattern> patterns;
    patterns.reserve(count);
    for (std::size_t index = 0; index < count; ++index) {
        TestPattern pattern{std::string(width, '0')};
        if (index == 1) {
            pattern.bits.assign(width, '1');
        } else if (index == 2) {
            for (std::size_t bit = 1; bit < width; bit += 2) pattern.bits[bit] = '1';
        } else if (index > 2) {
            for (char& bit : pattern.bits) bit = random() & 1U ? '1' : '0';
        }
        patterns.push_back(std::move(pattern));
    }
    return patterns;
}

struct Measurement {
    double milliseconds;
    double coverage;
};

Measurement measure(const FaultSimulator& simulator, const Circuit& circuit,
                    const std::vector<Fault>& faults, const std::vector<TestPattern>& patterns)
{
    const auto warmup = simulator.simulate(circuit, faults, patterns);
    volatile std::size_t observed = warmup.detectedFaults.size();
    std::vector<double> times;
    times.reserve(5);
    double coverage = 0;
    for (int repetition = 0; repetition < 5; ++repetition) {
        const auto start = std::chrono::steady_clock::now();
        const auto result = simulator.simulate(circuit, faults, patterns);
        const auto stop = std::chrono::steady_clock::now();
        observed += result.detectedFaults.size();
        coverage = result.faultCoveragePercent.value_or(0);
        times.push_back(std::chrono::duration<double, std::milli>(stop - start).count());
    }
    (void)observed;
    std::sort(times.begin(), times.end());
    return {times[times.size() / 2], coverage};
}

void run(const Case& item, const std::string& directory, std::ofstream& csv)
{
    const Circuit circuit = parseFile(directory + '/' + item.circuit + ".bench");
    const auto original = FaultGenerator::generate(circuit);
    std::vector<Fault> faults = item.uncollapsed
        ? original
        : FaultCollapser::collapse(circuit, original, CollapseMode::Equivalence).retainedFaults;
    if (item.faultLimit && faults.size() > item.faultLimit) {
        faults.resize(item.faultLimit);
    }
    const auto patterns = makePatterns(circuit.primaryInputs.size(), item.patternCount);
    const std::pair<SimulationMode, const char*> strategies[] = {
        {SimulationMode::Serial, "Serial"},
        {SimulationMode::PPSF, "PPSF"},
        {SimulationMode::SPPF, "SPPF"},
    };

    std::vector<Measurement> measured;
    measured.reserve(3);
    std::vector<std::vector<std::size_t>> reference;
    for (const auto& strategy : strategies) {
        const FaultSimulator simulator(strategy.first);
        const auto check = simulator.simulate(circuit, faults, patterns);
        if (strategy.first == SimulationMode::Serial) {
            reference = check.detectedByPattern;
        } else if (check.detectedByPattern != reference) {
            throw std::runtime_error(std::string(item.circuit) + " benchmark strategies disagree");
        }
        measured.push_back(measure(simulator, circuit, faults, patterns));
    }

    for (std::size_t index = 0; index < 3; ++index) {
        const double median = measured[index].milliseconds;
        const double speedup = measured[0].milliseconds / median;
        const double throughput = faults.size() * patterns.size() / (median / 1000.0);
        const double coverage = measured[index].coverage;
        std::cout << std::left << std::setw(8) << item.circuit << std::right
                  << std::setw(8) << faults.size() << std::setw(10) << patterns.size()
                  << std::setw(9) << strategies[index].second << std::setw(13)
                  << std::fixed << std::setprecision(3) << median << std::setw(11)
                  << std::setprecision(2) << speedup << std::setw(15)
                  << std::setprecision(0) << throughput << std::setw(10)
                  << std::setprecision(2) << coverage << '\n';
        csv << item.circuit << ',' << faults.size() << ',' << patterns.size() << ','
            << strategies[index].second << ',' << std::fixed << std::setprecision(6)
            << median << ',' << speedup << ',' << throughput << ',' << coverage << '\n';
    }
}

} // namespace

int main(int argc, char* argv[])
{
    if (argc != 3) {
        std::cerr << "Usage: fault_simulation_benchmark <benchmarks-directory> <output.csv>\n";
        return 1;
    }
    try {
        std::ofstream csv(argv[2]);
        if (!csv) throw std::runtime_error("could not open CSV output");
        csv << "circuit,faults,patterns,strategy,median_ms,speedup_vs_serial,"
               "fault_pattern_evaluations_per_second,fault_coverage_percent\n";
        std::cout << "Release benchmark: one warm-up and five timed runs per strategy; "
                     "median shown.\n";
        std::cout << "Circuit  Faults  Patterns Strategy   Median ms    Speedup    Eval/s       FC %\n";
        for (const Case& item : cases) run(item, argv[1], csv);
        std::cout << "CSV: " << argv[2] << '\n';
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
