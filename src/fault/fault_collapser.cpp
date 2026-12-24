#include "fault_collapser.hpp"

#include <algorithm>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace fatag {
namespace {

enum class SiteKind { Stem, GatePin, OutputTap };

struct FaultKey {
    SiteKind kind;
    NetId net;
    GateId gate;
    std::size_t pin;
    StuckAt value;

    bool operator==(const FaultKey& other) const
    {
        return kind == other.kind && net == other.net && gate == other.gate &&
               pin == other.pin && value == other.value;
    }
};

struct FaultKeyHash {
    std::size_t operator()(const FaultKey& key) const
    {
        std::size_t hash = static_cast<std::size_t>(key.kind);
        for (std::size_t part : {key.net, key.gate, key.pin,
                                 static_cast<std::size_t>(key.value)}) {
            hash ^= part + 0x9e3779b9U + (hash << 6) + (hash >> 2);
        }
        return hash;
    }
};

FaultKey keyFor(const FaultSite& site, StuckAt value)
{
    if (const auto* stem = std::get_if<NetStem>(&site)) {
        return {SiteKind::Stem, stem->net, 0, 0, value};
    }
    if (const auto* branch = std::get_if<GateInputBranch>(&site)) {
        return {SiteKind::GatePin, branch->net, branch->sink.gate, branch->sink.pin, value};
    }
    return {SiteKind::OutputTap, std::get<PrimaryOutputBranch>(site).net, 0, 0, value};
}

FaultKey inputKey(const Circuit& circuit, GateId gate, std::size_t pin, StuckAt value)
{
    const NetId net = circuit.gates[gate].inputs[pin];
    if (circuit.nets[net].fanoutCount() > 1) {
        return {SiteKind::GatePin, net, gate, pin, value};
    }
    return {SiteKind::Stem, net, 0, 0, value};
}

FaultKey outputKey(const Circuit& circuit, GateId gate, StuckAt value)
{
    return {SiteKind::Stem, circuit.gates[gate].output, 0, 0, value};
}

using FaultLookup = std::unordered_map<FaultKey, std::size_t, FaultKeyHash>;

std::optional<std::size_t> lookup(const FaultLookup& indices, const FaultKey& key)
{
    const auto found = indices.find(key);
    if (found == indices.end()) {
        return std::nullopt;
    }
    return found->second;
}

class DisjointSet {
public:
    explicit DisjointSet(std::size_t count) : parent_(count), size_(count, 1), preferred_(count)
    {
        std::iota(parent_.begin(), parent_.end(), 0);
        std::iota(preferred_.begin(), preferred_.end(), 0);
    }

    std::size_t find(std::size_t index)
    {
        while (parent_[index] != index) {
            parent_[index] = parent_[parent_[index]];
            index = parent_[index];
        }
        return index;
    }

    std::size_t representative(std::size_t index)
    {
        return preferred_[find(index)];
    }

    // Keep the input-side class representative, independently of the DSU root.
    void joinKeepingFirst(std::size_t first, std::size_t second)
    {
        std::size_t a = find(first);
        std::size_t b = find(second);
        if (a == b) {
            return;
        }
        const std::size_t preferred = preferred_[a];
        if (size_[a] < size_[b]) {
            std::swap(a, b);
        }
        parent_[b] = a;
        size_[a] += size_[b];
        preferred_[a] = preferred;
    }

private:
    std::vector<std::size_t> parent_;
    std::vector<std::size_t> size_;
    std::vector<std::size_t> preferred_;
};

void joinGateInputs(DisjointSet& classes, const FaultLookup& indices,
                    const Circuit& circuit, GateId gate, StuckAt inputValue,
                    StuckAt outputValue)
{
    std::optional<std::size_t> first;
    const auto& inputs = circuit.gates[gate].inputs;
    for (std::size_t pin = 0; pin < inputs.size(); ++pin) {
        const auto index = lookup(indices, inputKey(circuit, gate, pin, inputValue));
        if (!index) {
            continue;
        }
        if (first) {
            classes.joinKeepingFirst(*first, *index);
        } else {
            first = index;
        }
    }
    if (first) {
        if (const auto output = lookup(indices, outputKey(circuit, gate, outputValue))) {
            classes.joinKeepingFirst(*first, *output);
        }
    }
}

void joinUnary(DisjointSet& classes, const FaultLookup& indices, const Circuit& circuit,
               GateId gate, StuckAt inputValue, StuckAt outputValue)
{
    const auto input = lookup(indices, inputKey(circuit, gate, 0, inputValue));
    const auto output = lookup(indices, outputKey(circuit, gate, outputValue));
    if (input && output) {
        classes.joinKeepingFirst(*input, *output);
    }
}

void buildEquivalence(const Circuit& circuit, const FaultLookup& indices, DisjointSet& classes)
{
    // Topological order makes an upstream input-side representative survive a
    // chain of equivalent gates, including forward references in BENCH files.
    for (GateId gate : circuit.topologicalOrder) {
        switch (circuit.gates[gate].type) {
        case GateType::AND:
            joinGateInputs(classes, indices, circuit, gate, StuckAt::Zero, StuckAt::Zero);
            break;
        case GateType::NAND:
            joinGateInputs(classes, indices, circuit, gate, StuckAt::Zero, StuckAt::One);
            break;
        case GateType::OR:
            joinGateInputs(classes, indices, circuit, gate, StuckAt::One, StuckAt::One);
            break;
        case GateType::NOR:
            joinGateInputs(classes, indices, circuit, gate, StuckAt::One, StuckAt::Zero);
            break;
        case GateType::NOT:
            joinUnary(classes, indices, circuit, gate, StuckAt::Zero, StuckAt::One);
            joinUnary(classes, indices, circuit, gate, StuckAt::One, StuckAt::Zero);
            break;
        case GateType::BUFF:
            joinUnary(classes, indices, circuit, gate, StuckAt::Zero, StuckAt::Zero);
            joinUnary(classes, indices, circuit, gate, StuckAt::One, StuckAt::One);
            break;
        case GateType::XOR:
        case GateType::XNOR:
            break;
        }
    }
}

struct ClassIndex {
    std::vector<std::size_t> ofFault;
    std::vector<std::size_t> representative;
};

ClassIndex indexClasses(DisjointSet& classes, std::size_t count)
{
    ClassIndex result;
    result.ofFault.resize(count);
    std::unordered_map<std::size_t, std::size_t> classByRoot;
    classByRoot.reserve(count);
    for (std::size_t fault = 0; fault < count; ++fault) {
        const std::size_t root = classes.find(fault);
        const auto [entry, inserted] = classByRoot.emplace(root, result.representative.size());
        if (inserted) {
            result.representative.push_back(classes.representative(fault));
        }
        result.ofFault[fault] = entry->second;
    }
    return result;
}

void addDominance(const Circuit& circuit, const FaultLookup& indices, const ClassIndex& classes,
                  std::vector<std::pair<std::size_t, std::size_t>>& edges,
                  std::vector<DominanceImplication>& implications)
{
    for (GateId gate = 0; gate < circuit.gates.size(); ++gate) {
        StuckAt inputValue;
        StuckAt outputValue;
        switch (circuit.gates[gate].type) {
        case GateType::AND: inputValue = StuckAt::One; outputValue = StuckAt::One; break;
        case GateType::NAND: inputValue = StuckAt::One; outputValue = StuckAt::Zero; break;
        case GateType::OR: inputValue = StuckAt::Zero; outputValue = StuckAt::Zero; break;
        case GateType::NOR: inputValue = StuckAt::Zero; outputValue = StuckAt::One; break;
        default: continue;
        }

        const auto output = lookup(indices, outputKey(circuit, gate, outputValue));
        if (!output) {
            continue;
        }
        for (std::size_t pin = 0; pin < circuit.gates[gate].inputs.size(); ++pin) {
            const auto input = lookup(indices, inputKey(circuit, gate, pin, inputValue));
            if (!input) {
                continue;
            }
            const std::size_t from = classes.ofFault[*input];
            const std::size_t to = classes.ofFault[*output];
            if (from != to) {
                edges.emplace_back(from, to);
                implications.push_back({classes.representative[from], classes.representative[to],
                                        gate, pin});
            }
        }
    }
    std::sort(edges.begin(), edges.end());
    edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
}

// Iterative Kosaraju avoids recursion depth limits on deep benchmark circuits.
std::vector<std::size_t> componentsOf(
    const std::vector<std::vector<std::size_t>>& graph,
    const std::vector<std::vector<std::size_t>>& reverse,
    std::size_t& componentCount)
{
    const std::size_t count = graph.size();
    std::vector<bool> visited(count);
    std::vector<std::size_t> finish;
    finish.reserve(count);
    for (std::size_t start = 0; start < count; ++start) {
        if (visited[start]) {
            continue;
        }
        visited[start] = true;
        std::vector<std::pair<std::size_t, std::size_t>> stack{{start, 0}};
        while (!stack.empty()) {
            auto& [node, next] = stack.back();
            if (next == graph[node].size()) {
                finish.push_back(node);
                stack.pop_back();
            } else {
                const std::size_t neighbor = graph[node][next++];
                if (!visited[neighbor]) {
                    visited[neighbor] = true;
                    stack.emplace_back(neighbor, 0);
                }
            }
        }
    }

    const std::size_t unassigned = count;
    std::vector<std::size_t> component(count, unassigned);
    componentCount = 0;
    for (auto it = finish.rbegin(); it != finish.rend(); ++it) {
        if (component[*it] != unassigned) {
            continue;
        }
        std::vector<std::size_t> stack{*it};
        component[*it] = componentCount;
        while (!stack.empty()) {
            const std::size_t node = stack.back();
            stack.pop_back();
            for (std::size_t neighbor : reverse[node]) {
                if (component[neighbor] == unassigned) {
                    component[neighbor] = componentCount;
                    stack.push_back(neighbor);
                }
            }
        }
        ++componentCount;
    }
    return component;
}

std::vector<std::size_t> retainedForClasses(
    const ClassIndex& classes, const std::vector<std::pair<std::size_t, std::size_t>>& edges)
{
    const std::size_t count = classes.representative.size();
    std::vector<std::vector<std::size_t>> graph(count), reverse(count);
    for (const auto& [from, to] : edges) {
        graph[from].push_back(to);
        reverse[to].push_back(from);
    }

    std::size_t componentCount = 0;
    const auto component = componentsOf(graph, reverse, componentCount);
    std::vector<std::size_t> best(componentCount, classes.ofFault.size());
    std::vector<std::size_t> indegree(componentCount);
    std::vector<std::vector<std::size_t>> outgoing(componentCount);
    for (std::size_t index = 0; index < count; ++index) {
        best[component[index]] = std::min(best[component[index]], classes.representative[index]);
    }
    for (const auto& [from, to] : edges) {
        const std::size_t a = component[from], b = component[to];
        if (a != b) {
            outgoing[a].push_back(b);
            ++indegree[b];
        }
    }

    std::vector<std::size_t> sources;
    for (std::size_t id = 0; id < componentCount; ++id) {
        if (indegree[id] == 0) {
            sources.push_back(id);
        }
    }
    std::sort(sources.begin(), sources.end(), [&best](std::size_t a, std::size_t b) {
        return best[a] < best[b];
    });

    const std::size_t unassigned = classes.ofFault.size();
    std::vector<std::size_t> owner(componentCount, unassigned);
    for (std::size_t source : sources) {
        std::vector<std::size_t> stack{source};
        while (!stack.empty()) {
            const std::size_t current = stack.back();
            stack.pop_back();
            if (owner[current] != unassigned) {
                continue;
            }
            owner[current] = best[source];
            for (std::size_t next : outgoing[current]) {
                stack.push_back(next);
            }
        }
    }

    std::vector<std::size_t> retained(count);
    for (std::size_t index = 0; index < count; ++index) {
        retained[index] = owner[component[index]];
    }
    return retained;
}

} // namespace

CollapseResult FaultCollapser::collapse(const Circuit& circuit, const std::vector<Fault>& faults,
                                       CollapseMode mode)
{
    FaultLookup indices;
    indices.reserve(faults.size());
    for (std::size_t index = 0; index < faults.size(); ++index) {
        if (!indices.emplace(keyFor(faults[index].site, faults[index].value), index).second) {
            throw std::invalid_argument("fault list contains a duplicate site and stuck-at value");
        }
    }

    DisjointSet disjoint(faults.size());
    if (mode == CollapseMode::Equivalence || mode == CollapseMode::Both) {
        buildEquivalence(circuit, indices, disjoint);
    }
    const ClassIndex classes = indexClasses(disjoint, faults.size());

    CollapseResult result;
    result.equivalenceRepresentative.resize(faults.size());
    result.retainedFor.resize(faults.size());
    for (std::size_t index = 0; index < faults.size(); ++index) {
        result.equivalenceRepresentative[index] =
            classes.representative[classes.ofFault[index]];
    }

    std::vector<std::pair<std::size_t, std::size_t>> edges;
    if (mode == CollapseMode::Dominance || mode == CollapseMode::Both) {
        addDominance(circuit, indices, classes, edges, result.dominanceImplications);
    }
    const auto retainedClass = retainedForClasses(classes, edges);
    for (std::size_t index = 0; index < faults.size(); ++index) {
        result.retainedFor[index] = retainedClass[classes.ofFault[index]];
        if (result.retainedFor[index] == index) {
            result.retainedIndices.push_back(index);
            result.retainedFaults.push_back(faults[index]);
            continue;
        }
        const bool equivalent = result.equivalenceRepresentative[index] != index;
        const bool dominated = result.retainedFor[index] !=
                               result.equivalenceRepresentative[index];
        const RemovalReason reason = equivalent && dominated
            ? RemovalReason::EquivalentAndDominated
            : (equivalent ? RemovalReason::Equivalent : RemovalReason::Dominated);
        result.removed.push_back({index, result.equivalenceRepresentative[index],
                                  result.retainedFor[index], reason});
    }
    return result;
}

} // namespace fatag
