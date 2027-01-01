#include "s_parameter_viewer_model.h"

#include "group_delay.h"
#include "s_parameter_data.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace {
// Same magnitude floor as magnitude_dB: keeps return loss finite for a perfect match.
constexpr double kMagnitudeFloor = 1e-12;
} // namespace

SParameterViewerModel::AddResult SParameterViewerModel::addComponent(const std::string &key,
                                                                     const std::string &label,
                                                                     const std::string &filepath) {
    if (contains(key))
        return AddResult::AlreadyAdded;

    SParameterData data;
    if (filepath.empty() || !data.load(filepath))
        return AddResult::LoadFailed;

    Component component;
    component.key = key;
    component.label = uniqueLabel(label);
    component.source_path = filepath;
    component.num_ports = data.numPorts();
    component.file_info = data.fileInfo();

    const int parameter_count = data.paramCount();
    const int num_ports = data.numPorts();
    component.traces.reserve(static_cast<std::size_t>(parameter_count));
    for (int index = 0; index < parameter_count; ++index) {
        Trace trace;
        trace.index = index;
        trace.label = parameterName(index, num_ports);
        trace.color_slot = m_next_color_slot++;
        trace.reflection = num_ports > 0 && index / num_ports == index % num_ports;
        trace.frequencies_Hz = data.freqs();
        trace.magnitude_dB.reserve(trace.frequencies_Hz.size());
        trace.phase_deg.reserve(trace.frequencies_Hz.size());
        if (trace.reflection) {
            trace.gamma.reserve(trace.frequencies_Hz.size());
            trace.return_loss_dB.reserve(trace.frequencies_Hz.size());
            trace.vswr.reserve(trace.frequencies_Hz.size());
        }
        for (std::size_t point = 0; point < data.freqs().size(); ++point) {
            const std::complex<double> value =
                data.params()[point][static_cast<std::size_t>(index)];
            const double magnitude = std::abs(value);
            trace.magnitude_dB.push_back(20.0 * std::log10(std::max(magnitude, kMagnitudeFloor)));
            trace.phase_deg.push_back(std::arg(value) * 180.0 / std::numbers::pi);
            if (trace.reflection) {
                trace.gamma.push_back(value);
                trace.return_loss_dB.push_back(-20.0 *
                                               std::log10(std::max(magnitude, kMagnitudeFloor)));
                trace.vswr.push_back(magnitude <= 0.0   ? 1.0
                                     : magnitude >= 1.0 ? std::numeric_limits<double>::infinity()
                                                        : (1.0 + magnitude) / (1.0 - magnitude));
            }
        }
        trace.phase_deg = rf_dsp::unwrapPhaseDeg(trace.phase_deg);
        trace.group_delay_s = rf_dsp::groupDelaySeconds(trace.frequencies_Hz, trace.phase_deg);
        component.traces.push_back(std::move(trace));
    }

    m_components.push_back(std::move(component));
    return AddResult::Added;
}

bool SParameterViewerModel::removeComponent(const std::string &key) {
    const auto found = std::find_if(m_components.begin(), m_components.end(),
                                    [&key](const Component &c) { return c.key == key; });
    if (found == m_components.end())
        return false;
    m_components.erase(found);
    return true;
}

void SParameterViewerModel::clear() { m_components.clear(); }

bool SParameterViewerModel::contains(const std::string &key) const {
    return findComponent(key) != nullptr;
}

const SParameterViewerModel::Component *
SParameterViewerModel::findComponent(const std::string &key) const {
    const auto found = std::find_if(m_components.begin(), m_components.end(),
                                    [&key](const Component &c) { return c.key == key; });
    return found == m_components.end() ? nullptr : &*found;
}

bool SParameterViewerModel::setComponentVisible(const std::string &key, bool visible) {
    for (Component &component : m_components) {
        if (component.key == key) {
            component.visible = visible;
            return true;
        }
    }
    return false;
}

bool SParameterViewerModel::setParameterVisible(const std::string &key, int parameter_index,
                                                bool visible) {
    for (Component &component : m_components) {
        if (component.key != key)
            continue;
        for (Trace &trace : component.traces) {
            if (trace.index == parameter_index) {
                trace.visible = visible;
                return true;
            }
        }
        return false;
    }
    return false;
}

bool SParameterViewerModel::componentVisible(const std::string &key) const {
    const Component *component = findComponent(key);
    return component != nullptr && component->visible;
}

bool SParameterViewerModel::parameterVisible(const std::string &key, int parameter_index) const {
    const Component *component = findComponent(key);
    if (component == nullptr)
        return false;
    for (const Trace &trace : component->traces)
        if (trace.index == parameter_index)
            return trace.visible;
    return false;
}

std::vector<SParameterViewerModel::LegendEntry> SParameterViewerModel::legendEntries() const {
    std::vector<LegendEntry> entries;
    for (const Component &component : m_components) {
        for (const Trace &trace : component.traces) {
            LegendEntry entry;
            entry.component_key = component.key;
            entry.component_label = component.label;
            entry.parameter_label = trace.label;
            entry.color_slot = trace.color_slot;
            entry.visible = component.visible && trace.visible;
            entries.push_back(std::move(entry));
        }
    }
    return entries;
}

std::vector<SParameterViewerModel::LegendEntry> SParameterViewerModel::visibleEntries() const {
    std::vector<LegendEntry> entries;
    for (const Component &component : m_components) {
        if (!component.visible)
            continue;
        for (const Trace &trace : component.traces) {
            if (!trace.visible)
                continue;
            LegendEntry entry;
            entry.component_key = component.key;
            entry.component_label = component.label;
            entry.parameter_label = trace.label;
            entry.color_slot = trace.color_slot;
            entry.visible = true;
            entries.push_back(std::move(entry));
        }
    }
    return entries;
}

std::string SParameterViewerModel::uniqueLabel(const std::string &label) const {
    const auto labelUsed = [this](const std::string &candidate) {
        return std::any_of(m_components.begin(), m_components.end(),
                           [&candidate](const Component &c) { return c.label == candidate; });
    };
    if (!labelUsed(label))
        return label;
    for (int suffix = 2;; ++suffix) {
        const std::string candidate = label + " (" + std::to_string(suffix) + ")";
        if (!labelUsed(candidate))
            return candidate;
    }
}

std::string SParameterViewerModel::parameterName(int parameter_index, int num_ports) {
    if (num_ports <= 0 || parameter_index < 0 || parameter_index >= num_ports * num_ports)
        return {};
    const int row = parameter_index / num_ports;
    const int column = parameter_index % num_ports;
    return "S" + std::to_string(row + 1) + std::to_string(column + 1);
}
