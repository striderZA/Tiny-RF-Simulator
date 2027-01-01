#pragma once

#include "spectrum.h"

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class IComponentEngine;
class NodeGraphEngine;

// The app implements this factory so the runner stays independent of app/UI.
class IMeasurementChainScratch {
  public:
    virtual ~IMeasurementChainScratch() = default;
    virtual IComponentEngine *createClone(std::string_view type, int id) = 0;
};

// Resolves live graph nodes and creates a fresh, disposable clone environment.
// The scratch implementation owns its graph and all clones for the pass.
class IMeasurementChainHost {
  public:
    virtual ~IMeasurementChainHost() = default;
    virtual IComponentEngine *componentForNode(int graph_node_id) const = 0;
    virtual std::unique_ptr<IMeasurementChainScratch> beginScratchPass() const = 0;
};

// The measured circuit: every component on a forward path from Point A's
// component to Point B's component, including parallel branches that rejoin
// at a switch, combiner, or other multi-port component. components[0] is Point
// A's own component, never cloned because the stimulus replaces its output;
// components[1..] are cloned and run in this topological order, ending at
// Point B's component. Each edge feeds input port `input_port` of
// components[to] from output port `output_port` of components[from]; an edge
// from components[0] carries the stimulus. Point B can select any output port
// on components.back().
struct MeasurementChainPath {
    struct Edge {
        std::size_t from = 0;
        int output_port = 0;
        std::size_t to = 0;
        int input_port = 0;
    };
    std::vector<IComponentEngine *> components;
    std::vector<Edge> edges; // sorted by (to, input_port, from, output_port)
    int point_b_output_port = 0;

    std::string signature() const;
    std::string unavailableReason() const;
};

// Returns nullopt when Point A is not the output feeding the path, Point B is
// unreachable from Point A, or the circuit cannot be reproduced by one feed-forward clone pass:
// it has a cycle or an unregistered component; an input is fed from outside the circuit (e.g. a
// second live source); one input pin has two links; or Point A's component feeds the circuit
// through more than one output, where the shared stimulus would ignore how that component divides
// its signal (e.g. the throw of a 1:2 switch). A multi-input component (RF switch, combiner, or
// multi-port passive) is included when every connected input traces back to the single source at
// Point A; its unconnected inputs stay absent, exactly as in the live circuit.
std::optional<MeasurementChainPath> findMeasurementChainPath(const NodeGraphEngine &graph,
                                                             const IMeasurementChainHost &host,
                                                             int point_a_pin, int point_b_pin);

class IsolatedChainRunner {
  public:
    explicit IsolatedChainRunner(const IMeasurementChainHost &host);
    bool prepare(const MeasurementChainPath &path);
    // Feeds the stimulus to every input linked from Point A's component and
    // runs the clones in order. The returned spectrum is owned by a scratch
    // clone and is invalidated by the next run() call or this runner's
    // destruction.
    const Spectrum *run(const Spectrum &stimulus);

    struct ConversionRun {
        std::string_view issue;
        const Spectrum *output = nullptr;
    };
    // One mixer conversion on the feed-forward path: keep only the selected product of the
    // selected input-plane tone at the mixer's output; noise is unchanged.
    struct ConversionStage {
        std::size_t mixer_index = 0; // index into path.components
        bool sum = false;            // false: difference |f - LO|, true: sum f + LO
        double lo_Hz = 0.0;
        double input_Hz = 0.0;  // selected tone frequency at the mixer input
        double output_Hz = 0.0; // selected product frequency at the mixer output
    };
    ConversionRun runConversion(const Spectrum &stimulus,
                                const std::vector<ConversionStage> &stages);
    // Noise coverage at every contributing image frequency on every plane along the conversion.
    std::optional<double> conversionNoiseDensity(const MeasurementChainPath &path,
                                                 const Spectrum &stimulus,
                                                 const std::vector<ConversionStage> &stages) const;

  private:
    const IMeasurementChainHost &m_host;
    std::unique_ptr<IMeasurementChainScratch> m_scratch;
    // Mirrors path.components; m_clones[0] stays null because Point A's
    // component is never cloned.
    std::vector<IComponentEngine *> m_clones;
    // (clone index, input port) of every input the stimulus feeds.
    std::vector<std::pair<std::size_t, std::size_t>> m_stimulus_inputs;
    int m_point_b_output_port = 0;
};
