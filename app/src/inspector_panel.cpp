#include "inspector_panel.h"
#include "adc_engine.h"
#include "amplifier_engine.h"
#include "antenna_engine.h"
#include "antenna_widget.h"
#include "attenuator_engine.h"
#include "coax_cable_engine.h"
#include "combiner4_engine.h"
#include "combiner_engine.h"
#include "common.h"
#include "component_library.h"
#include "component_provenance.h"
#include "digital_step_attenuator_engine.h"
#include "equalizer_engine.h"
#include "ideal_filter_engine.h"
#include "imgui.h"
#include "imnodes.h"
#include "logging_core.h"
#include "mixer_engine.h"
#include "pfb_channelizer_engine.h"
#include "rf_switch_1to3_engine.h"
#include "rf_switch_1to4_engine.h"
#include "rf_switch_2to1_engine.h"
#include "rf_switch_3to1_engine.h"
#include "rf_switch_4to1_engine.h"
#include "rf_switch_engine.h"
#include "rf_view_ui.h"
#include "s21_profile_engine.h"
#include "signal_generator_engine.h"
#include "splitter4_engine.h"
#include "splitter_engine.h"
#include "ui_theme.h"
#include "utils.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <sstream>

#include "component_registry.h"
#include "file_dialog_service.h"

InspectorPanel::InspectorPanel(const NodeGraphEngine &graph, const ComponentRegistry &components,
                               EditorCommands &editor_commands)
    : m_graph(graph), m_components(&components), m_editor_commands(editor_commands),
      m_tx_antenna_widget(std::make_unique<AntennaTxWidget>()),
      m_rx_antenna_widget(std::make_unique<AntennaRxWidget>()) {}
InspectorPanel::~InspectorPanel() = default;

namespace {

using DrawerFn = std::function<void(InspectorPanel &, IComponentEngine &)>;

// Canonical type key -> property drawer. Built once; registerDrawers() copies
// each entry onto the matching ComponentTypeRegistry row, and hasDrawer()
// lets tests assert every registered type has inspector coverage.
const std::map<std::string_view, DrawerFn> &drawerMap() {
    static const std::map<std::string_view, DrawerFn> drawers = {
        {"generator",
         [](InspectorPanel &p, IComponentEngine &e) {
             p.drawGeneratorProperties(static_cast<SignalGeneratorEngine &>(e), e.id());
         }},
        {"amplifier",
         [](InspectorPanel &p, IComponentEngine &e) {
             p.drawAmplifierProperties(static_cast<AmplifierEngine &>(e), e.id());
         }},
        {"splitter",
         [](InspectorPanel &p, IComponentEngine &e) {
             p.drawSplitterProperties(static_cast<SplitterEngine &>(e), e.id());
         }},
        {"splitter_1to4",
         [](InspectorPanel &p, IComponentEngine &e) {
             p.drawSplitter4Properties(static_cast<Splitter4Engine &>(e), e.id());
         }},
        {"mixer",
         [](InspectorPanel &p, IComponentEngine &e) {
             p.drawMixerProperties(static_cast<MixerEngine &>(e), e.id());
         }},
        {"adc",
         [](InspectorPanel &p, IComponentEngine &e) {
             p.drawAdcProperties(static_cast<AdcEngine &>(e), e.id());
         }},
        {"pfb",
         [](InspectorPanel &p, IComponentEngine &e) {
             p.drawPFBProperties(static_cast<PFBChannelizerEngine &>(e));
         }},
        {"filter",
         [](InspectorPanel &p, IComponentEngine &e) {
             p.drawIdealFilterProperties(static_cast<IdealFilterEngine &>(e), e.id());
         }},
        {"coax",
         [](InspectorPanel &p, IComponentEngine &e) {
             p.drawCoaxCableProperties(static_cast<CoaxCableEngine &>(e), e.id());
         }},
        {"equalizer",
         [](InspectorPanel &p, IComponentEngine &e) {
             p.drawEqualizerProperties(static_cast<EqualizerEngine &>(e), e.id());
         }},
        {"attenuator",
         [](InspectorPanel &p, IComponentEngine &e) {
             p.drawAttenuatorProperties(static_cast<AttenuatorEngine &>(e), e.id());
         }},
        {"antenna",
         [](InspectorPanel &p, IComponentEngine &e) {
             p.drawAntennaProperties(static_cast<AntennaEngine &>(e), e.id());
         }},
        {"s21_profile",
         [](InspectorPanel &p, IComponentEngine &e) {
             p.drawS21ProfileProperties(static_cast<S21ProfileEngine &>(e));
         }},
        {"digital_step_attenuator",
         [](InspectorPanel &p, IComponentEngine &e) {
             p.drawDigitalStepAttenuatorProperties(static_cast<DigitalStepAttenuatorEngine &>(e),
                                                   e.id());
         }},
        {"combiner",
         [](InspectorPanel &p, IComponentEngine &e) {
             p.drawCombinerProperties(static_cast<CombinerEngine &>(e), e.id());
         }},
        {"combiner_4to1",
         [](InspectorPanel &p, IComponentEngine &e) {
             p.drawCombiner4Properties(static_cast<Combiner4Engine &>(e), e.id());
         }},
        {"rf_switch_spdt",
         [](InspectorPanel &p, IComponentEngine &e) {
             p.drawRFSwitchProperties(static_cast<RFSwitchEngine &>(e), e.id());
         }},
        {"rf_switch_spdt_2to1",
         [](InspectorPanel &p, IComponentEngine &e) {
             p.drawRFSwitch2to1Properties(static_cast<RFSwitch2to1Engine &>(e), e.id());
         }},
        {"rf_switch_sp3t_1to3",
         [](InspectorPanel &p, IComponentEngine &e) {
             p.drawRFSwitch1to3Properties(static_cast<RFSwitch1to3Engine &>(e), e.id());
         }},
        {"rf_switch_sp3t_3to1",
         [](InspectorPanel &p, IComponentEngine &e) {
             p.drawRFSwitch3to1Properties(static_cast<RFSwitch3to1Engine &>(e), e.id());
         }},
        {"rf_switch_sp4t_1to4",
         [](InspectorPanel &p, IComponentEngine &e) {
             p.drawRFSwitch1to4Properties(static_cast<RFSwitch1to4Engine &>(e), e.id());
         }},
        {"rf_switch_sp4t_4to1",
         [](InspectorPanel &p, IComponentEngine &e) {
             p.drawRFSwitch4to1Properties(static_cast<RFSwitch4to1Engine &>(e), e.id());
         }},
    };
    return drawers;
}

} // namespace

void InspectorPanel::registerDrawers(ComponentTypeRegistry &registry) {
    const auto &drawers = drawerMap();
    for (auto *d : registry.all()) {
        auto it = drawers.find(d->type);
        if (it != drawers.end()) {
            d->draw_inspector = it->second;
        } else {
            // A registry row with no drawer used to end up with an empty
            // properties panel silently; fail loudly so adding a component
            // type also registers a drawer here.
            LOG_ERROR("No inspector drawer registered for component type '%s'", d->type.c_str());
        }
    }
}

bool InspectorPanel::hasDrawer(std::string_view type) { return drawerMap().count(type) > 0; }

void InspectorPanel::setFileDialogService(FileDialogService *service) { m_dialogs = service; }

IComponentEngine *InspectorPanel::resolveEngine(int graph_node_id) {
    return m_components ? m_components->find(graph_node_id) : nullptr;
}

namespace {
const std::vector<std::string> kSparamFilters = {"S-parameter Files",
                                                 "*.s2p *.s3p *.s4p *.s5p *.s6p *.s7p *.s8p *.s9p"};
} // namespace

// One async Browse dialog for a component's file parameter. The completion
// re-resolves the engine by graph node id through the registry, so a
// component removed while its dialog is open cannot dangle; `apply` runs
// only when the engine still exists and the user picked a path.
template <typename Apply>
void browseFile(InspectorPanel &panel, FileDialogService *dialogs, IComponentEngine *engine,
                const char *title, std::vector<std::string> filters, Apply apply) {
    if (!dialogs || !engine)
        return;
    const int graph_node_id = engine->graphNodeId();
    dialogs->requestOpenFile(
        title, std::move(filters),
        [&panel, graph_node_id, apply = std::move(apply)](const std::vector<std::string> &result) {
            if (result.empty())
                return;
            auto *current = panel.resolveEngine(graph_node_id);
            if (!current)
                return;
            apply(*current, result[0]);
            // The completion runs between frames, so a
            // per-draw flag would be lost: commit the
            // edit right here, through the same path a
            // drawer's parameter edit takes.
            if (auto on_change = panel.onParamChange)
                on_change();
        });
}

InspectorPanel::Hit InspectorPanel::findSelected() const {
    int n = ImNodes::NumSelectedNodes();
    if (n != 1)
        return {nullptr, nullptr};

    int selected_id = -1;
    ImNodes::GetSelectedNodes(&selected_id);

    auto *engine = m_components->find(selected_id);
    if (!engine)
        return {nullptr, nullptr};

    return {ComponentTypeRegistry::instance().find(engine->type_name()), engine};
}

std::string InspectorPanel::labelForHit(const Hit &hit) const {
    if (!hit.desc || !hit.engine)
        return "";
    return hit.desc->display_name + " " + std::to_string(hit.engine->id());
}

std::string InspectorPanel::selectionLabel() const {
    const int group_id = m_graph.selectedGroupId();
    if (group_id >= 0) {
        const Group *group = m_graph.groupById(group_id);
        return group ? group->name : std::string();
    }
    const Hit hit = findSelected();
    if (!hit.desc || !hit.engine)
        return "";
    // draw() may point the property controls at another PFB through the combo; the label names
    // the engine they edit, not the graph selection. The anchor is valid only while it refers to
    // this graph-selected PFB.
    IComponentEngine *edit_engine = hit.engine;
    if (hit.desc->type == "pfb") {
        const auto *pfb = static_cast<const PFBChannelizerEngine *>(hit.engine);
        if (m_pfb_combo_graph_id == pfb->id() && m_selected_pfb_index >= 0 &&
            m_selected_pfb_index < static_cast<int>(m_pfb_ptrs.size()) &&
            m_pfb_ptrs[m_selected_pfb_index])
            edit_engine = m_pfb_ptrs[m_selected_pfb_index];
    }
    return labelForHit(Hit{hit.desc, edit_engine});
}

void InspectorPanel::drawPartPicker(const IComponentEngine &engine) {
    const int node_id = engine.graphNodeId();
    std::string current;
    for (const GraphNode &node : m_graph.nodes()) {
        if (node.node_id == node_id)
            current = node.part_number;
    }
    // Only a library component has a part to change; a manual component shows no picker.
    if (current.empty() || !libraryParts || !onSwapLibraryPart)
        return;

    if (ImGui::BeginCombo("Part", current.c_str())) {
        for (const ComponentDefinition *definition : libraryParts()) {
            if (!definition)
                continue;
            const bool is_current =
                definition->part_number == current && definition->type == engine.type_name();
            std::string label = definition->part_number;
            if (ImGui::Selectable(label.c_str(), is_current) && !is_current) {
                m_pending_part = definition;
                m_pending_part_node = node_id;
            }
            if (is_current)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Replaces this part in place. Its position, links, probes, and group "
                          "membership are kept; the new part starts from its library parameters.");
    if (!m_part_swap_error.empty() && m_part_swap_error_node == node_id)
        ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "%s", m_part_swap_error.c_str());
}

void InspectorPanel::applyPendingPartSwap() {
    if (!m_pending_part)
        return;
    const ComponentDefinition *definition = m_pending_part;
    const int node_id = m_pending_part_node;
    m_pending_part = nullptr;
    m_pending_part_node = -1;
    m_part_swap_error = onSwapLibraryPart(node_id, *definition);
    m_part_swap_error_node = node_id;
}

void InspectorPanel::applyPendingRemove() {
    if (m_pending_remove_node < 0)
        return;
    const int node_id = m_pending_remove_node;
    m_pending_remove_node = -1;
    if (onRemoveNode)
        onRemoveNode(node_id);
}

void InspectorPanel::draw(const char *title, bool *p_open) {
    if (!ImGui::Begin(title, p_open)) {
        ImGui::End();
        return;
    }
    m_param_edited = false;

    const int gid = m_graph.selectedGroupId();
    if (gid >= 0) {
        drawGroupPanel(gid);
        if (m_param_edited && onParamChange)
            onParamChange();
        ImGui::End();
        return;
    }

    auto hit = findSelected();
    if (!hit.desc || !hit.engine) {
        ImGui::TextDisabled("Select a component in the Node Editor");

        ImGui::SeparatorText("View");
        if (m_viewToggles.log)
            ImGui::Checkbox("Log", m_viewToggles.log);
        if (m_viewToggles.node_editor)
            ImGui::Checkbox("Node Editor", m_viewToggles.node_editor);
        if (m_viewToggles.spectrum)
            ImGui::Checkbox("Spectrum Analyzer", m_viewToggles.spectrum);
        if (m_viewToggles.properties)
            ImGui::Checkbox("Properties", m_viewToggles.properties);

        ImGui::End();
        return;
    }

    m_param_edited = false;

    // The PFB multi-instance combo decides which PFB the panel edits. Keeping
    // a single "edited engine" means the header, the property controls, and the
    // Show-IQ-Plot / Show-Channelizer-Grid checkboxes always refer to the same
    // PFB. The graph-selected PFB is the default until the combo is used.
    IComponentEngine *edit_engine = hit.engine;
    if (hit.desc->type == "pfb") {
        auto *pfb = static_cast<PFBChannelizerEngine *>(hit.engine);
        if (m_pfb_combo_graph_id != pfb->id()) {
            // Graph selection moved to a different PFB (or the anchor was
            // dropped after an add/remove): follow the graph selection.
            m_pfb_combo_graph_id = pfb->id();
            m_selected_pfb_index = -1;
            for (int i = 0; i < static_cast<int>(m_pfb_ptrs.size()); ++i) {
                if (m_pfb_ptrs[i] == pfb) {
                    m_selected_pfb_index = i;
                    break;
                }
            }
        }
        if (m_selected_pfb_index >= 0 &&
            m_selected_pfb_index < static_cast<int>(m_pfb_ptrs.size()) &&
            m_pfb_ptrs[m_selected_pfb_index])
            edit_engine = m_pfb_ptrs[m_selected_pfb_index];
    }

    // One destructive control for the whole panel, in the header: the per-drawer Delete buttons
    // are gone. R2: the label comes from selectionLabel(), the same text the undo record uses.
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(selectionLabel().c_str());
    const ImGuiStyle &style = ImGui::GetStyle();
    const float remove_width = ImGui::CalcTextSize("Remove").x + 2.0f * style.FramePadding.x;
    // The clamp only prevents a negative SameLine argument: at 0.0f SameLine takes its no-offset
    // path, so the button follows the label. A panel narrower than the label plus the button
    // still extends the button past the content edge, where it may be clipped.
    const float raw_offset = ImGui::GetContentRegionMax().x - remove_width;
    ImGui::SameLine(raw_offset > 0.0f ? raw_offset : 0.0f);
    // The drawers still use edit_engine this frame, so the click records the node and
    // applyPendingRemove() takes it away after them.
    if (ui::dangerButton("Remove"))
        m_pending_remove_node = edit_engine->graphNodeId();
    ImGui::Separator();

    const auto provenance = componentProvenance(*edit_engine);
    ImGui::TextWrapped("Model: %s", provenance.model.c_str());
    for (const auto &source : provenance.sources) {
        if (source.file.empty())
            ImGui::TextWrapped("Data: %s", source.status.c_str());
        else
            ImGui::TextWrapped("Data: %s — %s", source.status.c_str(), source.file.c_str());
        if (!source.detail.empty())
            ImGui::TextWrapped("%s", source.detail.c_str());
    }

    drawPartPicker(*edit_engine);

    if (hit.desc->type == "pfb" && !m_pfb_ptrs.empty()) {
        std::string combo_label = "PFB##selector";
        std::string preview = "PFB " + std::to_string(edit_engine->id());
        if (ImGui::BeginCombo(combo_label.c_str(), preview.c_str())) {
            for (int i = 0; i < static_cast<int>(m_pfb_ptrs.size()); ++i) {
                if (!m_pfb_ptrs[i])
                    continue;
                bool selected = (i == m_selected_pfb_index);
                std::string item = "PFB " + std::to_string(m_pfb_ptrs[i]->id());
                if (ImGui::Selectable(item.c_str(), &selected))
                    m_selected_pfb_index = i;
                if (selected)
                    ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
    }

    if (hit.desc->draw_inspector)
        hit.desc->draw_inspector(*this, *edit_engine);

    if (m_param_edited && onParamChange)
        onParamChange();

    applyPendingPartSwap();
    applyPendingRemove();
    ImGui::End();
}

// The block's identity in key order, such as "TEMP=-40 VG=2.5": its VAR and COND values
// and any DEVICE defaults it inherits. A block with no identity reads "(no VAR or COND)".
static std::string ampfBlockLabel(const AmpfBlock &block) {
    if (block.identity.empty())
        return "(no VAR or COND)";
    std::ostringstream label;
    bool first = true;
    for (const auto &[key, value] : block.identity) {
        label << (first ? "" : " ") << key << '=' << value;
        first = false;
    }
    return label.str();
}

// Public seam: the amplifier S-parameter Browse button, reused by tests that
// drive the async completion without rendering the drawer.
void InspectorPanel::browseSparamFile(AmplifierEngine &engine) {
    browseFile(*this, m_dialogs, &engine, "Select S-parameter file", kSparamFilters,
               [this](IComponentEngine &current, const std::string &path) {
                   static_cast<AmplifierEngine &>(current).setSParamFilepath(path);
                   LOG_INFO("Amplifier S-param file: %s", path.c_str());
               });
}

void InspectorPanel::drawAmplifierProperties(AmplifierEngine &engine, int index) {
    (void)index;

    ImGui::SeparatorText("Mode");
    const char *amp_modes[] = {"Ideal", "S-Parameter"};
    int amp_mode_idx = engine.sparamMode() ? 1 : 0;
    if (ImGui::Combo("##amp_mode", &amp_mode_idx, amp_modes, IM_ARRAYSIZE(amp_modes))) {
        engine.setSParamMode(amp_mode_idx == 1);
        m_param_edited = true;
    }

    if (amp_mode_idx == 1) {
        ImGui::TextWrapped("File: %s", engine.sparamFilepath().c_str());
        if (ImGui::Button("Browse##amp_sparam")) {
            browseSparamFile(engine);
        }
        if (engine.sparamLoaded()) {
            ImGui::TextDisabled("Points: %zu | Ports: %d", engine.sparamData().freqs().size(),
                                engine.sparamData().numPorts());
            ImGui::TextDisabled("Band: %.4g-%.4g GHz (outside held at edge)",
                                engine.sparamData().freqs().front() / 1e9,
                                engine.sparamData().freqs().back() / 1e9);
        } else if (!engine.sparamFilepath().empty()) {
            ImGui::TextColored(ImVec4(1, 0, 0, 1), "Failed to load file");
        }
    }

    if (engine.sparamMode()) {
        ImGui::BeginDisabled();
        double g = engine.gain_dB();
        utils::inputDouble("Gain (dB)", g, 1, 10, "%.1f", -10.0, 40.0);
        ImGui::EndDisabled();
    } else {
        double gain = engine.gain_dB();
        if (utils::inputDouble("Gain (dB)", gain, 1, 10, "%.1f", -10.0, 40.0)) {
            engine.setGain_dB(gain);
            m_param_edited = true;
        }
    }

    double nf = engine.nf_dB();
    if (utils::inputDouble("NF (dB)", nf, 0.1, 10, "%.1f", 0.0, 30.0)) {
        engine.setNF_dB(nf);
        m_param_edited = true;
    }

    bool nonlin = engine.enableNonlinear();
    if (ImGui::Checkbox("Enable Nonlinearity", &nonlin)) {
        engine.setEnableNonlinear(nonlin);
        m_param_edited = true;
    }

    if (nonlin) {
        double oip2 = engine.oip2_dBm();
        if (utils::inputDouble("OIP2 (dBm)", oip2, 1, 10, "%.1f", -100.0, 200.0)) {
            engine.setOIP2_dBm(oip2);
            m_param_edited = true;
        }

        // An AMP file in use sets OIP3 from its frequency table, so this scalar is inactive.
        // An active amp-f block replaces the AMP file; the scalar fills any gap in its values.
        ImGui::BeginDisabled(engine.ampLoaded() && !engine.ampfBlockSelected());
        double oip3 = engine.oip3_dBm();
        if (utils::inputDouble("OIP3 (dBm)", oip3, 1, 10, "%.1f", -100.0, 200.0)) {
            engine.setOIP3_dBm(oip3);
            m_param_edited = true;
        }
        ImGui::EndDisabled();

        double p1db = engine.p1db_dBm();
        if (utils::inputDouble("P1dB (dBm)", p1db, 1, 10, "%.1f", -100.0, 200.0)) {
            engine.setP1dB_dBm(p1db);
            m_param_edited = true;
        }

        ImGui::SeparatorText("AMP Intercepts");
        ImGui::TextWrapped("File: %s",
                           engine.ampFilepath().empty() ? "none" : engine.ampFilepath().c_str());
        if (ImGui::Button("Browse##amp_intercepts")) {
            browseFile(*this, m_dialogs, &engine, "Select AMP file", {"AMP Files", "*.amp"},
                       [this](IComponentEngine &current, const std::string &path) {
                           static_cast<AmplifierEngine &>(current).setAmpFilepath(path);
                           LOG_INFO("Amplifier AMP file: %s", path.c_str());
                       });
        }
        if (!engine.ampFilepath().empty()) {
            ImGui::SameLine();
            if (ImGui::Button("Clear##amp_intercepts")) {
                engine.setAmpFilepath("");
                m_param_edited = true;
            }
        }
        if (engine.ampLoaded() && engine.ampfBlockSelected()) {
            ImGui::TextDisabled("Replaced by the amp-f block below.");
        } else if (engine.ampLoaded()) {
            ImGui::TextDisabled("Intercepts from AMP file: %s",
                                engine.ampData()->oip3 ? "OIP3 table" : "IIP3 plus gain");
        } else if (!engine.ampError().empty()) {
            ImGui::TextColored(ImVec4(1, 0, 0, 1), "%s", engine.ampError().c_str());
        }

        ImGui::SeparatorText("amp-f File");
        ImGui::TextWrapped("File: %s",
                           engine.ampfFilepath().empty() ? "none" : engine.ampfFilepath().c_str());
        if (ImGui::Button("Browse##ampf_intercepts")) {
            browseFile(*this, m_dialogs, &engine, "Select amp-f file",
                       {"amp-f Files", "*.ampf *.txt"},
                       [this](IComponentEngine &current, const std::string &path) {
                           static_cast<AmplifierEngine &>(current).setAmpfFilepath(path);
                           LOG_INFO("Amplifier amp-f file: %s", path.c_str());
                       });
        }
        if (!engine.ampfFilepath().empty()) {
            ImGui::SameLine();
            if (ImGui::Button("Clear##ampf_intercepts")) {
                engine.setAmpfFilepath("");
                m_param_edited = true;
            }
        }
        if (const AmpfFile *file = engine.ampfData()) {
            const AmpfSelection selection = selectAmpfBlock(*file, engine.ampfSelection());
            const std::string preview = selection.match == AmpfMatch::One
                                            ? ampfBlockLabel(*selection.block)
                                            : std::string("(none selected)");
            if (ImGui::BeginCombo("Block##ampf_block", preview.c_str())) {
                const bool automatic = engine.ampfSelection().empty();
                if (ImGui::Selectable("(automatic)##ampf_block", automatic)) {
                    engine.setAmpfSelection({});
                    m_param_edited = true;
                }
                for (size_t i = 0; i < file->blocks.size(); ++i) {
                    const AmpfBlock &block = file->blocks[i];
                    const bool chosen =
                        selection.match == AmpfMatch::One && selection.block == &block;
                    const std::string label =
                        ampfBlockLabel(block) + "##ampf_block_" + std::to_string(i);
                    if (ImGui::Selectable(label.c_str(), chosen)) {
                        engine.setAmpfSelection(block.identity);
                        m_param_edited = true;
                    }
                }
                ImGui::EndCombo();
            }
        }
        if (engine.ampfBlockSelected()) {
            ImGui::TextDisabled("OIP2 and OIP3 come from the selected block; the scalar fields "
                                "apply where it has no value.");
        } else if (!engine.ampfError().empty()) {
            ImGui::TextColored(ImVec4(1, 0, 0, 1), "%s", engine.ampfError().c_str());
        }
    }
}

void InspectorPanel::drawMixerProperties(MixerEngine &engine, int index) {
    (void)index;
    double lo = engine.loFreq_Hz();
    if (utils::inputFrequency("LO Frequency (MHz)", lo, 1.0, 100.0, "%.0f", 0.0, 100e9)) {
        engine.setLoFreq_Hz(lo);
        m_param_edited = true;
    }

    double gain = engine.conversionGain_dB();
    if (utils::inputDouble("Conv. Gain (dB)", gain, 1, 10, "%.1f", -30.0, 30.0)) {
        engine.setConversionGain_dB(gain);
        m_param_edited = true;
    }

    double nf = engine.nf_dB();
    if (utils::inputDouble("NF (dB)", nf, 0.1, 10, "%.1f", 0.0, 30.0)) {
        engine.setNF_dB(nf);
        m_param_edited = true;
    }
}

void InspectorPanel::drawSplitterProperties(SplitterEngine &engine, int index) {
    (void)index;
    ImGui::TextDisabled("Splitter: 1 input, 2 outputs, -3 dB split loss");

    bool sparam_mode = engine.sparamMode();
    if (ImGui::Checkbox("S-parameter mode", &sparam_mode)) {
        engine.setSParamMode(sparam_mode);
        m_param_edited = true;
    }

    if (sparam_mode) {
        ImGui::TextWrapped("File: %s", engine.sparamFilepath().c_str());
        if (ImGui::Button("Browse##split_sparam")) {
            browseFile(*this, m_dialogs, &engine, "Select S-parameter file", kSparamFilters,
                       [this](IComponentEngine &current, const std::string &path) {
                           static_cast<SplitterEngine &>(current).setSParamFilepath(path);
                           LOG_INFO("Splitter S-param file: %s", path.c_str());
                       });
        }
        if (engine.sparamLoaded() && engine.sparamData().numPorts() == 3) {
            ImGui::TextDisabled("Points: %zu | Ports: %d", engine.sparamData().freqs().size(),
                                engine.sparamData().numPorts());
        } else if (!engine.sparamFilepath().empty()) {
            ImGui::TextColored(ImVec4(1, 0, 0, 1),
                               "Failed to load file (a 3-port .s3p is required)");
        }
    }
}

void InspectorPanel::drawSplitter4Properties(Splitter4Engine &engine, int index) {
    (void)index;
    ImGui::TextDisabled("Splitter: 1 input, 4 outputs, -6.02 dB split loss");
    bool mode = engine.sparamMode();
    if (ImGui::Checkbox("S-parameter mode", &mode)) {
        engine.setSParamMode(mode);
        m_param_edited = true;
    }
    if (mode || (!engine.sparamFilepath().empty() &&
                 (!engine.sparamLoaded() || engine.sparamData().numPorts() != 5))) {
        ImGui::TextWrapped("File: %s", engine.sparamFilepath().c_str());
        if (ImGui::Button("Browse##split4_sparam"))
            browseFile(*this, m_dialogs, &engine, "Select S-parameter file", kSparamFilters,
                       [](IComponentEngine &current, const std::string &path) {
                           static_cast<Splitter4Engine &>(current).setSParamFilepath(path);
                       });
        if (engine.sparamLoaded() && engine.sparamData().numPorts() == 5)
            ImGui::TextDisabled("Points: %zu | Ports: 5", engine.sparamData().freqs().size());
        else if (!engine.sparamFilepath().empty())
            ImGui::TextColored(ImVec4(1, 0, 0, 1),
                               "Failed to load file (a 5-port .s5p is required)");
    }
}

void InspectorPanel::drawS21ProfileProperties(S21ProfileEngine &engine) {
    ImGui::Text("S21 Profile");
    ImGui::Separator();

    bool view = engine.node().view_enabled;
    if (ImGui::Checkbox("Measure", &view)) {
        engine.node().view_enabled = view;
        m_param_edited = true;
    }

    const auto &freqs = engine.pointsFreqs_Hz();
    const auto &gains = engine.pointsGain_dB();

    if (freqs.empty()) {
        ImGui::TextDisabled("No table: pass-through (0 dB)");
        ImGui::TextDisabled("Add a point to shape the S21 gain.");
    } else {
        ImGui::TextDisabled("Band: %.4g-%.4g GHz (outside held at edge)", freqs.front() / 1e9,
                            freqs.back() / 1e9);
        // Readout: the applied S21 gain at each input tone's frequency.
        const Spectrum *in_ref = engine.node().inputs.empty() ? nullptr : engine.node().inputs[0];
        if (in_ref && !in_ref->tones.empty()) {
            for (const auto &t : in_ref->tones)
                ImGui::TextDisabled("Gain @ %.4g GHz: %+.2f dB", std::abs(t.freq_Hz) / 1e9,
                                    engine.gainAt_Hz(t.freq_Hz));
        }
        // Per-point table: one frequency and one gain field per row, plus a
        // remove button. setPoints() sorts and dedups, so a per-keystroke
        // write-back would reorder rows under the still-active field. The
        // drawer therefore edits its own pending copy and calls setPoints()
        // only on a commit: the field is deactivated (enter or focus loss)
        // or a `-` button removes a row. The pending copy is a member keyed
        // by the engine's id, reset when the table changes shape.
        if (m_s21_pending_id != engine.id() || m_s21_pending_f.size() != freqs.size()) {
            m_s21_pending_id = engine.id();
            m_s21_pending_f.assign(freqs.begin(), freqs.end());
            m_s21_pending_g.assign(gains.begin(), gains.end());
        }

        bool changed = false;
        int remove_index = -1;
        ImGui::Columns(3, "##s21_points");
        ImGui::SetColumnWidth(0, 130.0f);
        ImGui::SetColumnWidth(1, 100.0f);
        ImGui::SetColumnWidth(2, 24.0f);
        ImGui::Separator();
        for (size_t i = 0; i < freqs.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            if (utils::inputFrequency("Freq (MHz)", m_s21_pending_f[i], 1.0, 100.0, "%.3f", 1.0,
                                      1e12) &&
                ImGui::IsItemDeactivatedAfterEdit())
                changed = true;
            ImGui::NextColumn();
            if (utils::inputDouble("Gain (dB)", m_s21_pending_g[i], 0.1, 1.0, "%.3f", -100.0,
                                   100.0) &&
                ImGui::IsItemDeactivatedAfterEdit())
                changed = true;
            ImGui::NextColumn();
            if (ImGui::Button("-")) {
                remove_index = static_cast<int>(i);
                changed = true;
            }
            ImGui::NextColumn();
            ImGui::PopID();
        }
        ImGui::Columns(1);
        if (changed)
            m_param_edited = true;
        if (remove_index >= 0) {
            m_s21_pending_f.erase(m_s21_pending_f.begin() + remove_index);
            m_s21_pending_g.erase(m_s21_pending_g.begin() + remove_index);
        }
        if (changed)
            engine.setPoints(m_s21_pending_f, m_s21_pending_g);
        if (changed || remove_index >= 0) {
            // setPoints() sorted the stored table; re-sync the pending copy so
            // the fields show the table the engine actually holds next frame.
            const auto &stored_f = engine.pointsFreqs_Hz();
            const auto &stored_g = engine.pointsGain_dB();
            m_s21_pending_id = engine.id();
            m_s21_pending_f.assign(stored_f.begin(), stored_f.end());
            m_s21_pending_g.assign(stored_g.begin(), stored_g.end());
        }
    }

    // Rendered for both the empty and non-empty table: a freshly placed
    // component must be able to get its first point from the Inspector.
    if (ImGui::Button("Add point")) {
        // New point sits 1 GHz above the current highest (or 1 GHz for the
        // first), carrying the last gain as a starting guess. Clamped into
        // the field's editable range so the new row never renders flagged;
        // at the 1 GHz ceiling the clamped value dedups to nothing, so the
        // ceiling point grows downward instead.
        double f = freqs.empty() ? 1e9 : freqs.back() + 1e9;
        f = std::clamp(f, 1.0, 1e12);
        if (!freqs.empty() && f == freqs.back())
            f = freqs.back() - 1e9;
        double g = freqs.empty() ? 0.0 : gains.back();
        std::vector<double> nf(freqs.begin(), freqs.end()), ng(gains.begin(), gains.end());
        nf.push_back(f);
        ng.push_back(g);
        engine.setPoints(nf, ng);
        m_param_edited = true;
    }
}

void InspectorPanel::drawAntennaProperties(AntennaEngine &engine, int index) {
    (void)index;
    int role = static_cast<int>(engine.role());
    static const char *role_choices[] = {"TX", "RX"};
    if (ImGui::Combo("Role", &role, role_choices, IM_ARRAYSIZE(role_choices))) {
        nlohmann::ordered_json params = nlohmann::ordered_json::object();
        params["role"] = role;
        const ParamWriteResult result =
            m_editor_commands.setComponentParams(engine.graphNodeId(), params);
        if (!result.ok())
            ImGui::TextDisabled("%s", paramWriteMessage(result).c_str());
    }

    if (engine.role() == AntennaEngine::Role::Rx)
        m_rx_antenna_widget->draw(engine, m_param_edited);
    else
        m_tx_antenna_widget->draw(engine, m_param_edited);
}

void InspectorPanel::drawAdcProperties(AdcEngine &engine, int index) {
    (void)index;
    double fs = engine.fs_Hz();
    if (utils::inputFrequency("Fs (MHz)", fs, 1.0, 100.0, "%.0f", 1e3, 1e12)) {
        engine.setFs_Hz(fs);
        m_param_edited = true;
    }

    double nsd = engine.nsd_dBm_per_Hz();
    if (utils::inputDouble("NSD (dBm/Hz)", nsd, 1, 10, "%.1f", -250.0, -30.0)) {
        engine.setNsd_dBm_per_Hz(nsd);
        m_param_edited = true;
    }

    static const char *decimation_choices[] = {"1", "2", "4", "8"};
    int decimation_idx = 0;
    for (int i = 0; i < IM_ARRAYSIZE(decimation_choices); ++i) {
        if (engine.decimation() == (1 << i))
            decimation_idx = i;
    }
    if (ImGui::Combo("Decimation", &decimation_idx, decimation_choices,
                     IM_ARRAYSIZE(decimation_choices))) {
        engine.setDecimation(1 << decimation_idx);
        m_param_edited = true;
    }

    double nco = engine.ncoFsFraction();
    if (utils::inputDouble("NCO (×Fs)", nco, 0.01, 0.1, "%.3f", -0.5, 0.5)) {
        engine.setNcoFsFraction(nco);
        m_param_edited = true;
    }

    ImGui::SeparatorText("Non-idealities");

    bool clipping = engine.clippingEnabled();
    if (ImGui::Checkbox("Clip at Full Scale", &clipping)) {
        engine.setClippingEnabled(clipping);
        m_param_edited = true;
    }

    double full_scale = engine.fullScale_dBm();
    if (utils::inputDouble("Full Scale (dBm)", full_scale, 1, 10, "%.1f", -30.0, 60.0)) {
        engine.setFullScale_dBm(full_scale);
        m_param_edited = true;
    }

    double bits = engine.bits();
    if (utils::inputDouble("Resolution (bits)", bits, 1, 1, "%.0f", 0.0, 32.0)) {
        engine.setBits(static_cast<int>(std::lround(bits)));
        m_param_edited = true;
    }

    double enob = engine.enob();
    if (utils::inputDouble("ENOB (0 = bits)", enob, 0.1, 1.0, "%.1f", 0.0, 32.0)) {
        engine.setEnob(enob);
        m_param_edited = true;
    }

    double jitter_fs = engine.apertureJitter_fs();
    if (utils::inputDouble("Aperture Jitter (fs)", jitter_fs, 1, 10, "%.1f", 0.0, 1e6)) {
        engine.setApertureJitter_fs(jitter_fs);
        m_param_edited = true;
    }

    double sfdr = engine.sfdr_dBc();
    if (utils::inputDouble("SFDR (dBc, 0 = off)", sfdr, 1, 10, "%.1f", 0.0, 200.0)) {
        engine.setSfdr_dBc(sfdr);
        m_param_edited = true;
    }

    double spur_order = engine.spurOrder();
    if (utils::inputDouble("Spur Order", spur_order, 1, 1, "%.0f", 2.0, 5.0)) {
        engine.setSpurOrder(static_cast<int>(std::lround(spur_order)));
        m_param_edited = true;
    }

    if (engine.effectiveBits() > 0.0)
        ImGui::Text("Ideal SNR: %.1f dB (%.2g bits)", engine.idealSnr_dB(), engine.effectiveBits());
    else
        ImGui::TextDisabled("Quantization noise: off");

    const double jitter_s = engine.apertureJitter_fs() * 1e-15;
    if (jitter_s > 0.0 && std::isfinite(engine.inputFrequency_Hz()) &&
        engine.inputFrequency_Hz() > 0.0)
        ImGui::Text("Jitter SNR limit @ %.3g MHz: %.1f dB", engine.inputFrequency_Hz() / 1e6,
                    engine.jitterLimitedSnr_dB(engine.inputFrequency_Hz()));

    if (engine.clipped())
        ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f),
                           "Over-range: input clipped to full scale");
    else if (std::isfinite(engine.inputLevel_dBm()))
        ImGui::Text("Input: %.1f dBm | backoff %.1f dB", engine.inputLevel_dBm(),
                    engine.inputBackoff_dB());
    else
        ImGui::TextDisabled("Input: no tone");
}

void InspectorPanel::drawGeneratorProperties(SignalGeneratorEngine &engine, int index) {
    (void)index;
    if (ImGui::Checkbox("Measure", &engine.node().view_enabled)) {
        m_param_edited = true;
    }

    ImGui::TextDisabled("Output Sample Rate (for PFB chain):");
    double fs = engine.fs_Hz();
    if (utils::inputFrequency("Fs (MHz)", fs, 1.0, 100.0, "%.0f", 0.0, 100e9)) {
        engine.setFs_Hz(fs);
        m_param_edited = true;
    }

    ImGui::SeparatorText("Noise");
    double noise_temperature = engine.noiseTemperatureK();
    if (utils::inputDouble("Noise Temp (K)", noise_temperature, 10.0, 100.0, "%.0f", 0.0, 1e6)) {
        engine.setNoiseTemperatureK(noise_temperature);
        m_param_edited = true;
    }
    const double enr = engine.noiseEnrDb();
    if (std::isfinite(enr))
        ImGui::TextDisabled("ENR over 290 K: %.2f dB", enr);
    else
        ImGui::TextDisabled("ENR over 290 K: none (source at or below 290 K)");

    if (ImGui::BeginTable("gen_tones", 5, ImGuiTableFlags_Borders)) {
        ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 30.0f);
        ImGui::TableSetupColumn("Frequency (MHz)");
        ImGui::TableSetupColumn("Amplitude (dBm)");
        ImGui::TableSetupColumn("Phase (deg)");
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 40.0f);
        ImGui::TableHeadersRow();

        int to_delete = -1;
        for (int i = 0; i < static_cast<int>(engine.toneCount()); ++i) {
            ImGui::PushID(i);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Text("%d", i + 1);

            double freq = engine.tones()[i].freq_Hz;
            ImGui::TableNextColumn();
            bool f_ch =
                utils::inputFrequency("##freq", freq, 1.0, 100.0, "%.0f", MIN_FREQ, MAX_FREQ);

            double amp = engine.tones()[i].power_dBm;
            ImGui::TableNextColumn();
            bool a_ch = utils::inputDouble("##amp", amp, 1, 5, "%.0f", MIN_POWER, MAX_POWER);

            double phase = engine.tones()[i].phase_deg;
            ImGui::TableNextColumn();
            bool p_ch = utils::inputDouble("##phase", phase, 1, 10, "%.0f", -180.0, 180.0);

            if (f_ch || a_ch || p_ch) {
                engine.updateTone(i, freq, amp, phase);
                m_param_edited = true;
            }

            ImGui::TableNextColumn();
            if (ImGui::SmallButton("X"))
                to_delete = i;
            ImGui::PopID();
        }
        ImGui::EndTable();
        if (to_delete >= 0) {
            engine.removeTone(to_delete);
            m_param_edited = true;
        }
    }

    if (ImGui::Button("+ Add Tone")) {
        engine.addTone(100e6, -60.0);
        m_param_edited = true;
    }
}

void InspectorPanel::drawCoaxCableProperties(CoaxCableEngine &engine, int index) {
    (void)index;
    const CableSpec &p = engine.preset();

    // Preset combo
    {
        const char *preview = p.name;
        if (ImGui::BeginCombo("Model", preview)) {
            for (int i = 0; i < static_cast<int>(kCoaxCablePresets.size()); ++i) {
                bool selected = (i == engine.presetIndex());
                const bool calibrated = kCoaxCablePresets[i].calibrated;
                ImGui::BeginDisabled(!calibrated);
                if (ImGui::Selectable(kCoaxCablePresets[i].name, selected)) {
                    engine.setPresetIndex(i);
                    m_param_edited = true;
                }
                ImGui::EndDisabled();
                if (selected)
                    ImGui::SetItemDefaultFocus();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                    ImGui::BeginTooltip();
                    ImGui::Text("%s", kCoaxCablePresets[i].name);
                    if (!kCoaxCablePresets[i].calibrated) {
                        ImGui::TextUnformatted("Uncalibrated: no datasheet model.");
                        ImGui::TextUnformatted(
                            "Selection refused; a cable on this preset outputs nothing.");
                    } else {
                        ImGui::Text("K1 = %.6f dB/m", kCoaxCablePresets[i].K1_dB_per_m);
                        ImGui::Text("K2 = %.6f dB/m", kCoaxCablePresets[i].K2_dB_per_m);
                        ImGui::Text("Max freq: %.2f GHz", kCoaxCablePresets[i].max_freq_GHz);
                        ImGui::Text("Delay: %.3f ns/m", kCoaxCablePresets[i].delay_ns_per_m);
                    }
                    ImGui::EndTooltip();
                }
            }
            ImGui::EndCombo();
        }
    }

    // Length
    double L = engine.lengthM();
    if (utils::inputDouble("Length (m)", L, 0.01, 1.0, "%.3f", 0.0, 1000.0)) {
        engine.setLengthM(L);
        m_param_edited = true;
    }

    // Connector loss
    double conn = engine.connectorsLossDB();
    if (utils::inputDouble("Connector Loss (dB)", conn, 0.1, 1.0, "%.2f", -100.0, 100.0)) {
        engine.setConnectorsLossDB(conn);
        m_param_edited = true;
    }

    // Read-out at input centre frequency
    if (!engine.node().inputs.empty() && engine.node().inputs[0] &&
        !engine.node().inputs[0]->frequencies.empty()) {
        const auto &fin = engine.node().inputs[0]->frequencies;
        const double fc = (fin.front() + fin.back()) / 2.0;
        const double fc_clamped = std::clamp(std::abs(fc), 1.0, p.max_freq_GHz * 1e9);
        const double fc_MHz = fc_clamped / 1e6;
        const double loss_dB =
            (p.K1_dB_per_m * std::sqrt(fc_MHz) + p.K2_dB_per_m * fc_MHz) * engine.lengthM() +
            engine.connectorsLossDB();
        const double phase_shift =
            -360.0 * (fc_clamped / 1e9) * engine.lengthM() * p.delay_ns_per_m * 1e-3;
        ImGui::TextDisabled("Loss @ fc: %.3f dB", loss_dB);
        ImGui::TextDisabled("Phase shift @ fc: %.3f deg", phase_shift);
    } else {
        ImGui::TextDisabled("Loss @ fc: --");
        ImGui::TextDisabled("Phase shift @ fc: --");
    }

    ImGui::TextDisabled("Max freq: %.2f GHz  |  Delay: %.3f ns/m  |  Diameter: %.1f mm",
                        p.max_freq_GHz, p.delay_ns_per_m, p.diameter_mm);
}

void InspectorPanel::drawEqualizerProperties(EqualizerEngine &engine, int index) {
    (void)index;

    ImGui::SeparatorText("Mode");
    const char *eq_modes[] = {"Ideal", "S-Parameter"};
    int eq_mode_idx = engine.sparamMode() ? 1 : 0;
    if (ImGui::Combo("##eq_mode", &eq_mode_idx, eq_modes, IM_ARRAYSIZE(eq_modes))) {
        engine.setSParamMode(eq_mode_idx == 1);
        m_param_edited = true;
    }

    if (engine.sparamMode()) {
        ImGui::TextWrapped("File: %s", engine.sparamFilepath().c_str());
        if (ImGui::Button("Browse##eq_sparam")) {
            browseFile(*this, m_dialogs, &engine, "Select S-parameter file", kSparamFilters,
                       [this](IComponentEngine &current, const std::string &path) {
                           static_cast<EqualizerEngine &>(current).setSParamFilepath(path);
                       });
        }
        if (engine.sparamLoaded()) {
            ImGui::TextDisabled("Points: %zu | Ports: %d", engine.sparamData().freqs().size(),
                                engine.sparamData().numPorts());
            ImGui::TextDisabled("Band: %.4g-%.4g GHz (outside held at edge)",
                                engine.sparamData().freqs().front() / 1e9,
                                engine.sparamData().freqs().back() / 1e9);
        } else if (!engine.sparamFilepath().empty()) {
            ImGui::TextColored(ImVec4(1, 0, 0, 1), "Failed to load file");
        }
        ImGui::BeginDisabled();
    }

    double ref_gain = engine.refGain_dB();
    if (utils::inputDouble("Ref Gain (dB)", ref_gain, 1, 10, "%.1f", -40.0, 40.0)) {
        engine.setRefGain_dB(ref_gain);
        m_param_edited = true;
    }

    double ref_freq = engine.refFreq_Hz();
    if (utils::inputFrequency("Ref Freq (MHz)", ref_freq, 1.0, 100.0, "%.0f", 1.0, 100e9)) {
        engine.setRefFreq_Hz(ref_freq);
        m_param_edited = true;
    }

    double slope = engine.slope_dBPerDecade();
    if (utils::inputDouble("Slope (dB/dec)", slope, 0.1, 1.0, "%.1f", -100.0, 100.0)) {
        engine.setSlope_dBPerDecade(slope);
        m_param_edited = true;
    }

    if (engine.sparamMode())
        ImGui::EndDisabled();
}

void InspectorPanel::drawIdealFilterProperties(IdealFilterEngine &engine, int index) {
    (void)index;
    ImGui::Text("Ideal Filter");
    ImGui::Separator();

    bool view = engine.node().view_enabled;
    if (ImGui::Checkbox("Measure", &view)) {
        engine.node().view_enabled = view;
        m_param_edited = true;
    }

    ImGui::SeparatorText("Mode");
    const char *filter_modes[] = {"Ideal", "S-Parameter"};
    int f_mode_idx = engine.sparamMode() ? 1 : 0;
    if (ImGui::Combo("##filter_mode", &f_mode_idx, filter_modes, IM_ARRAYSIZE(filter_modes))) {
        engine.setSParamMode(f_mode_idx == 1);
        m_param_edited = true;
    }

    if (engine.sparamMode()) {
        ImGui::TextWrapped("File: %s", engine.sparamFilepath().c_str());
        if (ImGui::Button("Browse##filter_sparam")) {
            browseFile(*this, m_dialogs, &engine, "Select S-parameter file", kSparamFilters,
                       [this](IComponentEngine &current, const std::string &path) {
                           static_cast<IdealFilterEngine &>(current).setSParamFilepath(path);
                       });
        }
        if (engine.sparamLoaded()) {
            ImGui::TextDisabled("Points: %zu | Ports: %d", engine.sparamData().freqs().size(),
                                engine.sparamData().numPorts());
            ImGui::TextDisabled("Band: %.4g-%.4g GHz (outside held at edge)",
                                engine.sparamData().freqs().front() / 1e9,
                                engine.sparamData().freqs().back() / 1e9);
        }
        // Disable ideal-mode controls in S-param mode
        ImGui::BeginDisabled();
    }

    const char *type_names[] = {"LPF", "HPF", "BPF", "BSF"};
    int current = static_cast<int>(engine.filterType());
    if (ImGui::Combo("Type", &current, type_names, IM_ARRAYSIZE(type_names))) {
        // setFilterType() refuses a band type over an inverted stored pair (reachable from an
        // LPF with a stray fc_high); the stored type is then left as it was.
        try {
            engine.setFilterType(static_cast<FilterType>(current));
            m_param_edited = true;
        } catch (const std::invalid_argument &e) {
            LOG_WARN("Ideal filter type not changed: %s", e.what());
        }
    }

    FilterType ft = engine.filterType();
    if (ft == FilterType::LPF || ft == FilterType::HPF) {
        double fc = engine.fcLow_Hz();
        if (utils::inputFrequency("Cutoff", fc, 0.0, 2000.0, "%.0f", MIN_FREQ, MAX_FREQ)) {
            engine.setCutoff_Hz(fc);
            m_param_edited = true;
        }
    } else {
        double low = engine.fcLow_Hz();
        double high = engine.fcHigh_Hz();
        bool changed = false;
        if (utils::inputFrequency("Low Cutoff", low, 0.0, 2000.0, "%.0f", MIN_FREQ, MAX_FREQ)) {
            changed = true;
        }
        if (utils::inputFrequency("High Cutoff", high, 0.0, 2000.0, "%.0f", MIN_FREQ, MAX_FREQ)) {
            changed = true;
        }
        if (changed) {
            try {
                engine.setCutoffs_Hz(low, high);
                m_param_edited = true;
            } catch (const std::invalid_argument &e) {
                LOG_WARN("Ideal filter cutoff rejected: %s", e.what());
            }
        }
    }

    if (engine.sparamMode()) {
        ImGui::EndDisabled();
    }
}
void InspectorPanel::drawAttenuatorProperties(AttenuatorEngine &engine, int index) {
    (void)index;

    float atten_f = static_cast<float>(engine.attenuation());
    if (ImGui::DragFloat("Atten (dB)", &atten_f, 0.1f, 0.0f, 200.0f)) {
        engine.setAttenuation(static_cast<double>(atten_f));
        m_param_edited = true;
    }

    bool sparam_mode = engine.sparamMode();
    if (ImGui::Checkbox("S-param mode", &sparam_mode)) {
        engine.setSParamMode(sparam_mode);
        m_param_edited = true;
    }

    if (sparam_mode) {
        std::string path = engine.sparamFilepath();
        char path_buf[512];
        strncpy(path_buf, path.c_str(), sizeof(path_buf) - 1);
        path_buf[sizeof(path_buf) - 1] = '\0';
        if (ImGui::InputText("S-param file", path_buf, sizeof(path_buf))) {
            engine.setSParamFilepath(path_buf);
            m_param_edited = true;
        }
        if (engine.sparamLoaded()) {
            ImGui::TextDisabled("Band: %.4g-%.4g GHz (outside held at edge)",
                                engine.sparamData().freqs().front() / 1e9,
                                engine.sparamData().freqs().back() / 1e9);
        }
    }

    ImGui::Text("NF = %.2f dB", engine.attenuation());
}

void InspectorPanel::drawDigitalStepAttenuatorProperties(DigitalStepAttenuatorEngine &engine,
                                                         int index) {
    (void)index;

    // Bit depth, step size, reference insertion loss, and the digital code
    // are the four configurable values. Integer steppers suit the code: the
    // bit depth is configurable, so per-bit toggles would be ZX76-specific.
    int bits = engine.bitDepth();
    if (ImGui::InputInt("Bit Depth", &bits, 1, 1)) {
        const int previous = engine.bitDepth();
        engine.setBitDepth(bits);
        if (engine.bitDepth() == previous && bits < previous && engine.sparamMode())
            LOG_WARN("Remove measured mappings above the new code range before reducing bit depth");
        m_param_edited |= engine.bitDepth() != previous;
    }

    double step = engine.stepSize_dB();
    if (utils::inputDouble("Step Size (dB)", step, 0.1, 0.25, "%.2f", 0.0,
                           DigitalStepAttenuatorEngine::MAX_STEP_DB)) {
        engine.setStepSize(step);
        m_param_edited = true;
    }

    double ref_loss = engine.refInsertionLoss_dB();
    if (utils::inputDouble("Ref Insertion Loss (dB)", ref_loss, 0.1, 0.5, "%.2f", 0.0,
                           DigitalStepAttenuatorEngine::MAX_REF_LOSS_DB)) {
        engine.setRefInsertionLoss(ref_loss);
        m_param_edited = true;
    }

    int code = engine.code();
    if (ImGui::InputInt("Digital Code", &code, 1, 8)) {
        engine.setCode(code);
        m_param_edited = true;
    }

    if (engine.sparamMode()) {
        ImGui::TextUnformatted(engine.hoverSummary().c_str());
        const auto state = std::static_pointer_cast<const DigitalStepAttenuatorEngine::StateTable>(
            engine.pinnedFileState());
        for (const auto &[mapped_code, entry] : state->entries)
            ImGui::TextWrapped("Code %d: %s", mapped_code, entry.source.c_str());
    } else {
        ImGui::Text("Atten: %.2f dB (code %d/%d)", engine.totalAttenuation_dB(), engine.code(),
                    engine.maxCode());
    }

    const auto import = [](DigitalStepAttenuatorEngine &target, int selected_code,
                           const std::string &path) {
        const auto error = target.importMeasuredStates(
            nlohmann::json::array({{{"code", selected_code}, {"file", path}}}), true);
        if (!error.empty())
            LOG_WARN("%s", error.c_str());
        return error.empty();
    };
    if (ImGui::Button("Import / Replace Current Code") && m_dialogs) {
        const int node_id = engine.graphNodeId();
        const int selected_code = engine.code();
        const auto identity = engine.node().outputs.front().identity.value;
        m_dialogs->requestOpenFile(
            "Select a measured two-port Touchstone file", {"Touchstone", "*.s2p"},
            [this, node_id, selected_code, identity,
             import](const std::vector<std::string> &paths) {
                if (paths.empty())
                    return;
                auto *target = dynamic_cast<DigitalStepAttenuatorEngine *>(resolveEngine(node_id));
                if (target && target->node().outputs.front().identity.value == identity &&
                    import(*target, selected_code, paths.front()) && onParamChange)
                    onParamChange();
            });
    }
    if (engine.sparamDataPtr()) {
        if (ImGui::Button("Reload Current Code"))
            m_param_edited |= import(engine, engine.code(), engine.selectedSourcePath());
        ImGui::SameLine();
        if (ImGui::Button("Remove Current Mapping"))
            m_param_edited |= engine.removeMeasuredState(engine.code());
    }
}

void InspectorPanel::drawCombinerProperties(CombinerEngine &engine, int index) {
    (void)index;

    ImGui::TextDisabled("Combiner: 2 inputs → 1 output");

    bool sparam_mode = engine.sparamMode();
    if (ImGui::Checkbox("S-parameter mode", &sparam_mode)) {
        engine.setSParamMode(sparam_mode);
        m_param_edited = true;
    }

    if (sparam_mode) {
        ImGui::TextWrapped("File: %s", engine.sparamFilepath().c_str());
        if (ImGui::Button("Browse##comb_sparam")) {
            browseFile(*this, m_dialogs, &engine, "Select S-parameter file", kSparamFilters,
                       [this](IComponentEngine &current, const std::string &path) {
                           static_cast<CombinerEngine &>(current).setSParamFilepath(path);
                           LOG_INFO("Combiner S-param file: %s", path.c_str());
                       });
        }
        if (engine.sparamLoaded() && engine.sparamData().numPorts() == 3) {
            ImGui::TextDisabled("Points: %zu | Ports: %d", engine.sparamData().freqs().size(),
                                engine.sparamData().numPorts());
        } else if (!engine.sparamFilepath().empty()) {
            ImGui::TextColored(ImVec4(1, 0, 0, 1),
                               "Failed to load file (a 3-port .s3p is required)");
        }
    }

    ImGui::Text("Loss: -3 dB per input");
}

void InspectorPanel::drawCombiner4Properties(Combiner4Engine &engine, int index) {
    (void)index;
    ImGui::TextDisabled("Combiner: 4 inputs, 1 output, -6.02 dB per input");
    bool mode = engine.sparamMode();
    if (ImGui::Checkbox("S-parameter mode", &mode)) {
        engine.setSParamMode(mode);
        m_param_edited = true;
    }
    if (mode || (!engine.sparamFilepath().empty() &&
                 (!engine.sparamLoaded() || engine.sparamData().numPorts() != 5))) {
        ImGui::TextWrapped("File: %s", engine.sparamFilepath().c_str());
        if (ImGui::Button("Browse##comb4_sparam"))
            browseFile(*this, m_dialogs, &engine, "Select S-parameter file", kSparamFilters,
                       [](IComponentEngine &current, const std::string &path) {
                           static_cast<Combiner4Engine &>(current).setSParamFilepath(path);
                       });
        if (engine.sparamLoaded() && engine.sparamData().numPorts() == 5)
            ImGui::TextDisabled("Points: %zu | Ports: 5", engine.sparamData().freqs().size());
        else if (!engine.sparamFilepath().empty())
            ImGui::TextColored(ImVec4(1, 0, 0, 1),
                               "Failed to load file (a 5-port .s5p is required)");
    }
}

void InspectorPanel::drawRFSwitchProperties(RFSwitchEngine &engine, int index) {
    (void)index;

    ImGui::TextDisabled("SPDT: 1 pole → 2 throws");

    int active = engine.activeThrow();
    if (ImGui::RadioButton("T1", active == 0)) {
        engine.setActiveThrow(0);
        m_param_edited = true;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton("T2", active == 1)) {
        engine.setActiveThrow(1);
        m_param_edited = true;
    }

    double il = engine.insertionLoss_dB();
    if (utils::inputDouble("Insertion Loss (dB)", il, 0.1, 1.0, "%.2f", 0.0, 60.0)) {
        engine.setInsertionLoss_dB(il);
        m_param_edited = true;
    }

    double iso = engine.isolation_dB();
    if (utils::inputDouble("Isolation (dB)", iso, 1.0, 10.0, "%.1f", 0.0, 120.0)) {
        engine.setIsolation_dB(iso);
        m_param_edited = true;
    }

    // Single source of truth for the throw/loss status line: the same string
    // the node's hover tooltip shows.
    ImGui::TextUnformatted(engine.hoverSummary().c_str());
}

void InspectorPanel::drawRFSwitch2to1Properties(RFSwitch2to1Engine &engine, int index) {
    (void)index;

    ImGui::TextDisabled("SPDT: 2 throws → 1 pole");

    int active = engine.activeThrow();
    if (ImGui::RadioButton("T1", active == 0)) {
        engine.setActiveThrow(0);
        m_param_edited = true;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton("T2", active == 1)) {
        engine.setActiveThrow(1);
        m_param_edited = true;
    }

    double il = engine.insertionLoss_dB();
    if (utils::inputDouble("Insertion Loss (dB)", il, 0.1, 1.0, "%.2f", 0.0, 60.0)) {
        engine.setInsertionLoss_dB(il);
        m_param_edited = true;
    }

    double iso = engine.isolation_dB();
    if (utils::inputDouble("Isolation (dB)", iso, 1.0, 10.0, "%.1f", 0.0, 120.0)) {
        engine.setIsolation_dB(iso);
        m_param_edited = true;
    }

    // Single source of truth for the throw/loss status line: the same string
    // the node's hover tooltip shows (mirrors drawRFSwitchProperties).
    ImGui::TextUnformatted(engine.hoverSummary().c_str());
}
void drawSp3tProperties(auto &engine, const char *description, bool &edited) {
    ImGui::TextDisabled("%s", description);
    const int active = engine.activeThrow();
    for (int port = 0; port < 3; ++port) {
        if (port != 0)
            ImGui::SameLine();
        const char *label = port == 0 ? "T1" : port == 1 ? "T2" : "T3";
        if (ImGui::RadioButton(label, active == port)) {
            engine.setActiveThrow(port);
            edited = true;
        }
    }
    double il = engine.insertionLoss_dB();
    if (utils::inputDouble("Insertion Loss (dB)", il, 0.1, 1.0, "%.2f", 0.0, 60.0)) {
        engine.setInsertionLoss_dB(il);
        edited = true;
    }
    double iso = engine.isolation_dB();
    if (utils::inputDouble("Isolation (dB)", iso, 1.0, 10.0, "%.1f", 0.0, 120.0)) {
        engine.setIsolation_dB(iso);
        edited = true;
    }
    ImGui::TextUnformatted(engine.hoverSummary().c_str());
}

void InspectorPanel::drawRFSwitch1to3Properties(RFSwitch1to3Engine &engine, int index) {
    (void)index;
    drawSp3tProperties(engine, "SP3T: 1 pole → 3 throws", m_param_edited);
}

void InspectorPanel::drawRFSwitch3to1Properties(RFSwitch3to1Engine &engine, int index) {
    (void)index;
    drawSp3tProperties(engine, "SP3T: 3 throws → 1 pole", m_param_edited);
}
void drawSp4tProperties(auto &engine, const char *description, bool &edited) {
    ImGui::TextDisabled("%s", description);
    const int active = engine.activeThrow();
    for (int port = 0; port < 4; ++port) {
        if (port != 0)
            ImGui::SameLine();
        const char *label = port == 0 ? "T1" : port == 1 ? "T2" : port == 2 ? "T3" : "T4";
        if (ImGui::RadioButton(label, active == port)) {
            engine.setActiveThrow(port);
            edited = true;
        }
    }
    double il = engine.insertionLoss_dB();
    if (utils::inputDouble("Insertion Loss (dB)", il, 0.1, 1.0, "%.2f", 0.0, 60.0)) {
        engine.setInsertionLoss_dB(il);
        edited = true;
    }
    double iso = engine.isolation_dB();
    if (utils::inputDouble("Isolation (dB)", iso, 1.0, 10.0, "%.1f", 0.0, 120.0)) {
        engine.setIsolation_dB(iso);
        edited = true;
    }
    ImGui::TextUnformatted(engine.hoverSummary().c_str());
}

void InspectorPanel::drawRFSwitch1to4Properties(RFSwitch1to4Engine &engine, int index) {
    (void)index;
    drawSp4tProperties(engine, "SP4T: 1 pole → 4 throws", m_param_edited);
}

void InspectorPanel::drawRFSwitch4to1Properties(RFSwitch4to1Engine &engine, int index) {
    (void)index;
    drawSp4tProperties(engine, "SP4T: 4 throws → 1 pole", m_param_edited);
}

void InspectorPanel::drawGroupPanel(int group_id) {
    const Group *g = m_graph.groupById(group_id);
    if (!g) {
        m_editor_commands.selectGroup(-1);
        return;
    }

    static char name_buf[128];
    static int last_gid = -1;
    if (last_gid != group_id) {
        std::strncpy(name_buf, g->name.c_str(), sizeof(name_buf) - 1);
        name_buf[sizeof(name_buf) - 1] = '\0';
        last_gid = group_id;
    }

    ImGui::InputText("Name", name_buf, sizeof(name_buf));
    if (ImGui::IsItemDeactivatedAfterEdit())
        m_editor_commands.renameGroup(group_id, name_buf);

    ImGui::Separator();
    ImGui::Text("Members (%zu):", g->member_node_ids.size());
    ImGui::Indent();
    for (int nid : g->member_node_ids) {
        for (const auto &n : m_graph.nodes()) {
            if (n.node_id == nid) {
                ImGui::TextUnformatted(n.label.c_str());
                break;
            }
        }
    }
    ImGui::Unindent();

    if (!g->boundary_pins.empty()) {
        ImGui::Separator();
        ImGui::Text("Boundary pins:");
        ImGui::Indent();
        for (const auto &bp : g->boundary_pins) {
            const char *dir = bp.is_output ? "OUT" : "IN";
            ImGui::Text("%s -> \"%s\"", dir, bp.label.c_str());
        }
        ImGui::Unindent();
    }

    ImGui::Separator();
    if (ImGui::Button("Ungroup")) {
        if (m_editor_commands.removeGroup(group_id))
            last_gid = -1;
    }
}
void InspectorPanel::drawPFBProperties(PFBChannelizerEngine &engine) {
    int M = engine.channelCount();
    int K = engine.tapsPerBranch();
    float beta = static_cast<float>(engine.kaiserBeta());
    int ch = engine.activeChannel();

    if (ImGui::InputInt("Channels (M)", &M)) {
        if (M < 2)
            M = 2;
        if (M > 2048)
            M = 2048;
        engine.setChannelCount(M);
        m_param_edited = true;
    }

    if (ImGui::InputInt("Taps/Branch (K)", &K)) {
        if (K < 1)
            K = 1;
        if (K > 64)
            K = 64;
        engine.setTapsPerBranch(K);
        m_param_edited = true;
    }

    if (ImGui::SliderFloat("Kaiser Beta", &beta, 0.0f, 20.0f, "%.1f")) {
        engine.setKaiserBeta(beta);
        m_param_edited = true;
    }
    const char *sampling_labels[] = {"1x (critical)", "2x (oversampled)"};
    int sampling_ratio = engine.samplingRatio() - 1;
    if (ImGui::Combo("Sampling Ratio", &sampling_ratio, sampling_labels, 2)) {
        engine.setSamplingRatio(sampling_ratio + 1);
        m_param_edited = true;
    }
    if (engine.outputFs_Hz() > 0.0) {
        ImGui::Text("Channel output Fs: %.3f MHz", engine.outputFs_Hz() / 1e6);
    } else {
        ImGui::TextDisabled("Channel output Fs: waiting for ADC input");
    }

    if (ImGui::SliderInt("Active Channel", &ch, 0, engine.channelCount() - 1)) {
        engine.setActiveChannel(ch);
        m_param_edited = true;
    }

    const auto &channels = engine.channels();
    if (!channels.empty()) {
        const auto &active = channels[engine.activeChannel()];
        ImGui::Text("Ch %d: centre %.2f MHz, %.0f kHz -3 dB BW", active.channel_index,
                    active.center_freq_Hz / 1e6, active.bw3dB_Hz / 1e3);
        ImGui::Text("Bins in channel: %zu", active.bin_indices.size());
        ImGui::Text("Tones: %zu", active.tones.size());
        if (active.noise_W > 0.0 && std::isfinite(active.noise_W)) {
            const double noise_dBm = 10.0 * std::log10(active.noise_W) + 30.0;
            ImGui::Text("Integrated channel noise: %.2f dBm", noise_dBm);
        } else {
            ImGui::Text("Integrated channel noise: -- dBm");
        }
        if (active.enbw_Hz > 0.0 && std::isfinite(active.enbw_Hz)) {
            ImGui::Text("Effective noise bandwidth: %.3f MHz", active.enbw_Hz / 1e6);
        } else {
            ImGui::Text("Effective noise bandwidth: --");
        }
        const auto snr = engine.computeActiveChannelSNRdB();
        if (snr)
            ImGui::Text("SNR: %.2f dB", *snr);
        else
            ImGui::TextUnformatted("SNR: -- (no passband tone)");
        ImGui::TextDisabled("SNR: strongest passband tone / integrated noise");
    }
    ImGui::TextDisabled("Output 2 (full band): channelized reconstruction; tones at input level.");

    if (m_pfb_grid_visible && m_selected_pfb_index >= 0 &&
        m_selected_pfb_index < static_cast<int>(m_pfb_grid_visible->size())) {
        bool show = (*m_pfb_grid_visible)[m_selected_pfb_index];
        if (ImGui::Checkbox("Show PFB Channels", &show))
            (*m_pfb_grid_visible)[m_selected_pfb_index] = show;
    }
}
