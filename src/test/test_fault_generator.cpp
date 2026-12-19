#include "circuit/circuit_builder.hpp"
#include "fault/fault_generator.hpp"
#include "parser/parser.hpp"
#include "simulator/logic_simulator.hpp"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <variant>
#include <vector>

namespace {

using fatag::Circuit;
using fatag::Fault;
using fatag::FaultGenerator;
using fatag::FaultSite;
using fatag::GateId;
using fatag::GateInputBranch;
using fatag::InputPin;
using fatag::LogicSimulator;
using fatag::LogicValue;
using fatag::NetId;
using fatag::NetStem;
using fatag::PrimaryOutputBranch;
using fatag::StuckAt;

enum class SiteKind { Stem, GatePin, OutputTap };
using SiteKey = std::tuple<NetId, SiteKind, GateId, std::size_t>;

void require(bool condition, const std::string& message)
{
    if (!condition) {
        throw std::runtime_error(message);
    }
}

SiteKey siteKey(const FaultSite& site)
{
    if (const auto* stem = std::get_if<NetStem>(&site)) {
        return {stem->net, SiteKind::Stem, 0, 0};
    }
    if (const auto* branch = std::get_if<GateInputBranch>(&site)) {
        return {branch->net, SiteKind::GatePin, branch->sink.gate, branch->sink.pin};
    }
    return {std::get<PrimaryOutputBranch>(site).net, SiteKind::OutputTap, 0, 0};
}

std::vector<SiteKey> verifyPairs(const std::vector<Fault>& faults, const std::string& label)
{
    require(faults.size() % 2 == 0, label + ": expected pairs of faults");
    std::set<SiteKey> unique;
    std::vector<SiteKey> sites;
    for (std::size_t index = 0; index < faults.size(); index += 2) {
        const Fault& first = faults[index];
        const Fault& second = faults[index + 1];
        const auto site = siteKey(first.site);
        const std::string context = label + ": fault pair " + std::to_string(index / 2);
        require(first.value == StuckAt::Zero && second.value == StuckAt::One,
                context + " should contain SA0 followed by SA1");
        require(site == siteKey(second.site), context + " refers to two different sites");
        require(unique.insert(site).second, context + " duplicates a site");
        sites.push_back(site);
    }
    return sites;
}

void expectUnchanged(const Circuit& circuit, const Circuit& original)
{
    require(circuit.nets.size() == original.nets.size() &&
            circuit.gates.size() == original.gates.size() &&
            circuit.primaryInputs == original.primaryInputs &&
            circuit.primaryOutputs == original.primaryOutputs &&
            circuit.topologicalOrder == original.topologicalOrder && circuit.depth == original.depth,
            "fault generation changed circuit structure");

    for (NetId id = 0; id < circuit.nets.size(); ++id) {
        const auto& net = circuit.nets[id];
        const auto& before = original.nets[id];
        const auto samePin = [](const InputPin& a, const InputPin& b) {
            return a.gate == b.gate && a.pin == b.pin;
        };
        require(net.name == before.name && net.driver == before.driver &&
                net.isPrimaryOutput == before.isPrimaryOutput && net.level == before.level &&
                std::equal(net.fanout.begin(), net.fanout.end(),
                           before.fanout.begin(), before.fanout.end(), samePin),
                "fault generation changed net " + std::to_string(id));
    }

    for (GateId id = 0; id < circuit.gates.size(); ++id) {
        const auto& gate = circuit.gates[id];
        const auto& before = original.gates[id];
        require(gate.type == before.type && gate.output == before.output && gate.inputs == before.inputs &&
                gate.line == before.line && gate.column == before.column,
                "fault generation changed gate " + std::to_string(id));
    }
}

void testHandBuiltCircuit()
{
    Circuit circuit;
    circuit.nets = {
        {"unused", {}, {}},
        {"single", {}, {{1, 0}}},
        {"repeated", {}, {{0, 1}, {0, 0}, {2, 0}}},
        {"tapped", {}, {{2, 1}}, true},
        {"direct", {}, {}, true},
        {"and_out", 0, {}, true, 1},
        {"buf_out", 1, {}, false, 1},
        {"or_out", 2, {}, true, 1}
    };
    circuit.gates = {
        {fatag::GateType::AND, 5, {2, 2}, 6, 1},
        {fatag::GateType::BUFF, 6, {1}, 7, 1},
        {fatag::GateType::OR, 7, {2, 3}, 8, 1}
    };
    circuit.primaryInputs = {0, 1, 2, 3, 4};
    circuit.primaryOutputs = {7, 3, 4, 5};
    circuit.topologicalOrder = {0, 1, 2};
    circuit.depth = 1;

    const Circuit original = circuit;
    const std::vector<SiteKey> expected{
        {0, SiteKind::Stem, 0, 0},
        {1, SiteKind::Stem, 0, 0},
        {2, SiteKind::Stem, 0, 0},
        {2, SiteKind::GatePin, 0, 1},
        {2, SiteKind::GatePin, 0, 0},
        {2, SiteKind::GatePin, 2, 0},
        {3, SiteKind::Stem, 0, 0},
        {3, SiteKind::GatePin, 2, 1},
        {3, SiteKind::OutputTap, 0, 0},
        {4, SiteKind::Stem, 0, 0},
        {5, SiteKind::Stem, 0, 0},
        {6, SiteKind::Stem, 0, 0},
        {7, SiteKind::Stem, 0, 0}
    };

    const auto sites = verifyPairs(FaultGenerator::generate(circuit), "manual fixture");
    require(sites == expected, "manual fixture has incorrect site IDs, pin IDs, or ordering");
    expectUnchanged(circuit, original);
    require(verifyPairs(FaultGenerator::generate(circuit), "repeated generation") == sites,
            "generation order changed on the same circuit");
    expectUnchanged(circuit, original);
}

std::set<SiteKey> referenceSites(const Circuit& circuit)
{
    // Count destinations from gate inputs and the PO list independently of Net::fanout.
    std::vector<std::size_t> destinations(circuit.nets.size());
    for (const auto& gate : circuit.gates) {
        for (NetId net : gate.inputs) {
            ++destinations.at(net);
        }
    }
    for (NetId net : circuit.primaryOutputs) {
        ++destinations.at(net);
    }

    std::set<SiteKey> sites;
    for (NetId net = 0; net < destinations.size(); ++net) {
        sites.emplace(net, SiteKind::Stem, 0, 0);
    }
    for (GateId id = 0; id < circuit.gates.size(); ++id) {
        const auto& inputs = circuit.gates[id].inputs;
        for (std::size_t pin = 0; pin < inputs.size(); ++pin) {
            const NetId net = inputs[pin];
            if (destinations[net] > 1) {
                sites.emplace(net, SiteKind::GatePin, id, pin);
            }
        }
    }
    for (NetId net : circuit.primaryOutputs) {
        if (destinations[net] > 1) {
            sites.emplace(net, SiteKind::OutputTap, 0, 0);
        }
    }
    return sites;
}

std::vector<std::vector<LogicValue>> inputVectors(std::size_t width)
{
    std::vector<std::vector<LogicValue>> vectors;
    if (width <= 5) {
        const std::size_t count = std::size_t{1} << width;
        for (std::size_t pattern = 0; pattern < count; ++pattern) {
            auto& values = vectors.emplace_back(width, LogicValue::Zero);
            for (std::size_t bit = 0; bit < width; ++bit) {
                if ((pattern >> bit) & 1U) {
                    values[bit] = LogicValue::One;
                }
            }
        }
        return vectors;
    }

    vectors.emplace_back(width, LogicValue::Zero);
    vectors.emplace_back(width, LogicValue::One);
    auto& alternating = vectors.emplace_back(width, LogicValue::Zero);
    for (std::size_t bit = 1; bit < width; bit += 2) {
        alternating[bit] = LogicValue::One;
    }
    std::minstd_rand random(1);
    auto& sampled = vectors.emplace_back(width, LogicValue::Zero);
    for (auto& value : sampled) {
        value = (random() & 1U) ? LogicValue::One : LogicValue::Zero;
    }
    return vectors;
}

void rewireSite(Circuit& working, const Circuit& original, const FaultSite& site,
                NetId source, NetId replacement)
{
    if (const auto* branch = std::get_if<GateInputBranch>(&site)) {
        working.gates[branch->sink.gate].inputs[branch->sink.pin] = replacement;
        return;
    }
    if (std::holds_alternative<NetStem>(site)) {
        for (const InputPin& sink : original.nets[source].fanout) {
            working.gates[sink.gate].inputs[sink.pin] = replacement;
        }
    }
    if (original.nets[source].isPrimaryOutput) {
        const auto& outputs = original.primaryOutputs;
        const auto tap = std::find(outputs.begin(), outputs.end(), source);
        working.primaryOutputs[static_cast<std::size_t>(tap - outputs.begin())] = replacement;
    }
}

std::size_t simulateFaults(const Circuit& circuit, const std::vector<Fault>& faults,
                           const std::vector<std::vector<LogicValue>>& vectors,
                           const std::string& name)
{
    // Use a spare primary input to force the selected destinations in a test copy.
    Circuit working = circuit;
    const NetId forcedNet = working.nets.size();
    working.nets.push_back({"", {}, {}});
    working.primaryInputs.push_back(forcedNet);

    std::vector<bool> detected(faults.size());
    for (const auto& inputs : vectors) {
        const auto goodNets = LogicSimulator::evaluateNets(circuit, inputs);
        std::vector<LogicValue> goodOutputs;
        goodOutputs.reserve(circuit.primaryOutputs.size());
        for (NetId output : circuit.primaryOutputs) {
            goodOutputs.push_back(goodNets[output]);
        }

        auto forcedInputs = inputs;
        forcedInputs.push_back(LogicValue::Zero);
        for (std::size_t index = 0; index < faults.size(); ++index) {
            const Fault& fault = faults[index];
            const NetId source = std::visit([](const auto& site) { return site.net; }, fault.site);
            const auto forced = fault.value == StuckAt::Zero ? LogicValue::Zero : LogicValue::One;
            forcedInputs.back() = forced;

            rewireSite(working, circuit, fault.site, source, forcedNet);
            const auto badOutputs = LogicSimulator::evaluate(working, forcedInputs);
            rewireSite(working, circuit, fault.site, source, source);

            const bool changed = goodOutputs != badOutputs;
            const bool active = goodNets[source] != forced;
            if (changed && !active) {
                throw std::runtime_error(name + ": inactive fault changed a primary output");
            }
            const bool drivesOutput = circuit.nets[source].isPrimaryOutput &&
                                      !std::holds_alternative<GateInputBranch>(fault.site);
            if (active && drivesOutput && !changed) {
                throw std::runtime_error(name + ": active fault on a primary output was missed");
            }
            detected[index] = detected[index] || changed;
        }
    }
    return static_cast<std::size_t>(std::count(detected.begin(), detected.end(), true));
}

void testBenchmark(const char* path)
{
    const std::string name = std::filesystem::path(path).stem().string();
    std::ifstream input(path, std::ios::binary);
    require(static_cast<bool>(input), "could not open " + std::string(path));
    const Circuit circuit = fatag::CircuitBuilder::build(fatag::parseNetlist(input));
    const auto expected = referenceSites(circuit);
    const auto faults = FaultGenerator::generate(circuit);
    const auto sites = verifyPairs(faults, name);

    require(std::set<SiteKey>(sites.begin(), sites.end()) == expected,
            name + ": generated sites differ from gate input and output connectivity");
    const std::size_t stems = circuit.nets.size();
    const std::size_t branches = expected.size() - stems;
    if (name == "c17") {
        require(stems == 11 && branches == 6 && faults.size() == 34, "unexpected c17 fault counts");
    }
    if (name == "c432") {
        require(stems == 196 && branches == 236 && faults.size() == 864, "unexpected c432 fault counts");
    }

    const auto vectors = inputVectors(circuit.primaryInputs.size());
    const auto detected = simulateFaults(circuit, faults, vectors, name);
    require(detected > 0, name + ": no detectable fault observed on the test vectors");
    if (name == "c17") {
        require(detected == 34, "c17's exhaustive vectors should detect every fault");
    }
    std::cout << name << ": " << stems << " stems, " << branches << " branches, "
              << faults.size() << " faults, " << detected << " detected across "
              << vectors.size() << " vectors\n";
}

} // namespace

int main(int argc, char* argv[])
{
    if (argc < 2) {
        std::cerr << "Usage: test_fault_generator <netlist.bench> [netlist.bench ...]\n";
        return 1;
    }

    try {
        require(FaultGenerator::generate(Circuit{}).empty(), "a circuit with no nets has no faults");
        testHandBuiltCircuit();
        for (int index = 1; index < argc; ++index) {
            testBenchmark(argv[index]);
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
