#include "parallel_fault_strategy.hpp"

#include "simulator/fault/simulation_core.hpp"

#include <algorithm>

namespace fatag {
namespace {

// One word of lanes: bit 0 carries the fault-free circuit and bits 1..63 carry
// up to 63 faults, so a difference against bit 0 is a detection.
//
// Where one site's lanes are injected. Batches hold only their own sites and
// stamp them into shared full-width scratch arrays for the duration of the
// batch, so memory stays proportional to the circuit rather than to the circuit
// times the number of batches.
struct Injection {
    std::size_t index;
    detail::InjectionMask mask;
};

struct FaultBatch {
    std::size_t first = 0;
    std::size_t count = 0;
    std::uint64_t active = 0;
    std::vector<Injection> stems;      // Indexed by net.
    std::vector<Injection> branches;   // Indexed by flattened pin.
    std::vector<Injection> outputTaps; // Indexed by net.
    // Only these gates can take a value different from the fault-free run, so
    // the rest of the circuit is simulated once per pattern and left alone.
    std::vector<GateId> coneGates;
    std::vector<NetId> faultedInputs; // Primary inputs carrying a stem fault.
    std::vector<NetId> conePOs;
};

// Stamps a batch's sites into shared scratch arrays, and clears exactly those
// entries again on destruction.
class StampedBatch {
public:
    StampedBatch(const FaultBatch& batch, std::vector<detail::InjectionMask>& stems,
                 std::vector<detail::InjectionMask>& branches,
                 std::vector<detail::InjectionMask>& taps)
        : batch_(batch), stems_(stems), branches_(branches), taps_(taps)
    {
        for (const Injection& site : batch_.stems) stems_[site.index] = site.mask;
        for (const Injection& site : batch_.branches) branches_[site.index] = site.mask;
        for (const Injection& site : batch_.outputTaps) taps_[site.index] = site.mask;
    }
    ~StampedBatch()
    {
        for (const Injection& site : batch_.stems) stems_[site.index] = {};
        for (const Injection& site : batch_.branches) branches_[site.index] = {};
        for (const Injection& site : batch_.outputTaps) taps_[site.index] = {};
    }
    StampedBatch(const StampedBatch&) = delete;
    StampedBatch& operator=(const StampedBatch&) = delete;

private:
    const FaultBatch& batch_;
    std::vector<detail::InjectionMask>& stems_;
    std::vector<detail::InjectionMask>& branches_;
    std::vector<detail::InjectionMask>& taps_;
};

std::vector<std::size_t> pinOffsets(const Circuit& circuit, std::size_t& total)
{
    std::vector<std::size_t> offsets(circuit.gates.size());
    total = 0;
    for (GateId id = 0; id < circuit.gates.size(); ++id) {
        offsets[id] = total;
        total += circuit.gates[id].inputs.size();
    }
    return offsets;
}

std::vector<FaultBatch> makeBatches(const Circuit& circuit,
                                    const std::vector<detail::FaultLocation>& faults,
                                    const std::vector<std::size_t>& offsets,
                                    std::size_t pinTotal)
{
    std::vector<FaultBatch> batches;
    batches.reserve((faults.size() + 62) / 63);
    std::vector<char> affected(circuit.nets.size());
    std::vector<NetId> pending;
    // Scratch accumulators, reused by every batch and left zeroed after each.
    std::vector<detail::InjectionMask> stems(circuit.nets.size());
    std::vector<detail::InjectionMask> taps(circuit.nets.size());
    std::vector<detail::InjectionMask> branches(pinTotal);
    std::vector<std::size_t> stemSites, tapSites, branchSites;

    for (std::size_t first = 0; first < faults.size(); first += 63) {
        FaultBatch batch;
        batch.first = first;
        batch.count = std::min<std::size_t>(63, faults.size() - first);
        batch.active = detail::activeMask(batch.count + 1); // Bit 0 is fault-free.
        stemSites.clear(); tapSites.clear(); branchSites.clear();

        std::fill(affected.begin(), affected.end(), 0);
        pending.clear();
        auto reach = [&](NetId net) {
            if (affected[net]) return;
            affected[net] = 1;
            pending.push_back(net);
        };

        for (std::size_t local = 0; local < batch.count; ++local) {
            const auto& fault = faults[first + local];
            const std::uint64_t lane = std::uint64_t{1} << (local + 1);
            detail::InjectionMask* mask = nullptr;
            switch (fault.kind) {
            case detail::SiteKind::Stem:
                mask = &stems[fault.net];
                if (!mask->sa0 && !mask->sa1) stemSites.push_back(fault.net);
                reach(fault.net);
                break;
            case detail::SiteKind::GateInput: {
                const std::size_t slot = offsets[fault.gate] + fault.pin;
                mask = &branches[slot];
                if (!mask->sa0 && !mask->sa1) branchSites.push_back(slot);
                reach(circuit.gates[fault.gate].output);
                break;
            }
            case detail::SiteKind::OutputTap:
                mask = &taps[fault.net];
                if (!mask->sa0 && !mask->sa1) tapSites.push_back(fault.net);
                // A tap changes only the value observed at that one output.
                batch.conePOs.push_back(fault.net);
                break;
            }
            if (fault.stuck == StuckAt::Zero) mask->sa0 |= lane;
            else mask->sa1 |= lane;
        }

        for (std::size_t i = 0; i < pending.size(); ++i)
            for (const InputPin& pin : circuit.nets[pending[i]].fanout)
                reach(circuit.gates[pin.gate].output);

        for (GateId id : circuit.topologicalOrder)
            if (affected[circuit.gates[id].output]) batch.coneGates.push_back(id);
        for (NetId pi : circuit.primaryInputs)
            if (affected[pi]) batch.faultedInputs.push_back(pi);
        for (NetId output : circuit.primaryOutputs)
            if (affected[output]) batch.conePOs.push_back(output);

        std::sort(batch.conePOs.begin(), batch.conePOs.end());
        batch.conePOs.erase(std::unique(batch.conePOs.begin(), batch.conePOs.end()),
                            batch.conePOs.end());

        // Move the accumulated sites into the batch and zero the scratch again.
        for (std::size_t site : stemSites) { batch.stems.push_back({site, stems[site]}); stems[site] = {}; }
        for (std::size_t site : tapSites) { batch.outputTaps.push_back({site, taps[site]}); taps[site] = {}; }
        for (std::size_t site : branchSites) { batch.branches.push_back({site, branches[site]}); branches[site] = {}; }

        batches.push_back(std::move(batch));
    }
    return batches;
}

} // namespace

SimulationResult ParallelFaultStrategy::simulate(const Circuit& circuit,
                                                  const std::vector<Fault>& faults,
                                                  const std::vector<TestPattern>& patterns) const
{
    const auto parsed = detail::parsePatterns(circuit, patterns);
    const auto locations = detail::validateFaults(circuit, faults);
    std::size_t pinTotal = 0;
    const auto offsets = pinOffsets(circuit, pinTotal);
    const auto batches = makeBatches(circuit, locations, offsets, pinTotal);
    std::vector<std::vector<std::size_t>> detections(patterns.size());

    const std::uint64_t allLanes = ~std::uint64_t{0};
    std::vector<detail::PackedValue> good(circuit.nets.size());
    std::vector<detail::PackedValue> nets(circuit.nets.size());
    std::vector<detail::InjectionMask> stems(circuit.nets.size());
    std::vector<detail::InjectionMask> taps(circuit.nets.size());
    std::vector<detail::InjectionMask> branches(pinTotal);

    for (std::size_t pattern = 0; pattern < parsed.size(); ++pattern) {
        // The fault-free circuit, with every lane holding the same value.
        for (std::size_t input = 0; input < circuit.primaryInputs.size(); ++input) {
            detail::PackedValue value;
            if (parsed[pattern][input] != LogicValue::X) {
                value.known = allLanes;
                if (parsed[pattern][input] == LogicValue::One) value.ones = allLanes;
            }
            good[circuit.primaryInputs[input]] = value;
        }
        for (GateId id : circuit.topologicalOrder) {
            const Gate& gate = circuit.gates[id];
            good[gate.output] = detail::packedGate(gate.type, gate.inputs.size(), allLanes,
                [&](std::size_t pin) { return good[gate.inputs[pin]]; });
        }
        nets = good;

        for (const FaultBatch& batch : batches) {
            const StampedBatch stamped(batch, stems, branches, taps);
            for (NetId pi : batch.faultedInputs)
                nets[pi] = detail::inject(good[pi], stems[pi], batch.active);
            for (GateId id : batch.coneGates) {
                const Gate& gate = circuit.gates[id];
                const std::size_t base = offsets[id];
                auto value = detail::packedGate(gate.type, gate.inputs.size(), batch.active,
                    [&](std::size_t pin) {
                        return detail::inject(nets[gate.inputs[pin]],
                                              branches[base + pin], batch.active);
                    });
                nets[gate.output] = detail::inject(value, stems[gate.output], batch.active);
            }

            std::uint64_t detected = 0;
            for (NetId output : batch.conePOs) {
                const auto value = detail::inject(nets[output], taps[output], batch.active);
                if ((value.known & 1U) == 0) continue;
                const std::uint64_t faultyLanes = batch.active & ~std::uint64_t{1};
                detected |= (value.ones & 1U ? ~value.ones : value.ones) &
                            value.known & faultyLanes;
            }
            for (std::size_t local = 0; local < batch.count; ++local) {
                if (detected & (std::uint64_t{1} << (local + 1))) {
                    detections[pattern].push_back(batch.first + local);
                }
            }

            // Leave the array holding the fault-free values for the next batch.
            for (NetId net : batch.faultedInputs) nets[net] = good[net];
            for (GateId id : batch.coneGates) {
                const NetId output = circuit.gates[id].output;
                nets[output] = good[output];
            }
        }
    }
    return detail::finishResult(std::move(detections), faults.size());
}

} // namespace fatag
