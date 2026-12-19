#include "fault_generator.hpp"

namespace fatag {
namespace {

void addStuckAtPair(std::vector<Fault>& faults, const FaultSite& site)
{
    faults.push_back({site, StuckAt::Zero});
    faults.push_back({site, StuckAt::One});
}

} // namespace

std::vector<Fault> FaultGenerator::generate(const Circuit& circuit)
{
    std::vector<Fault> faults;
    faults.reserve(2 * circuit.nets.size());

    for (NetId id = 0; id < circuit.nets.size(); ++id) {
        const Net& net = circuit.nets[id];
        addStuckAtPair(faults, NetStem{id});
        if (net.fanoutCount() <= 1) {
            continue;
        }

        for (const InputPin& sink : net.fanout) {
            addStuckAtPair(faults, GateInputBranch{id, sink});
        }
        if (net.isPrimaryOutput) {
            addStuckAtPair(faults, PrimaryOutputBranch{id});
        }
    }

    return faults;
}

} // namespace fatag
