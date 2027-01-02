#pragma once

#include "signal_node.h"
#include "touchstone_parser.h"
#include <complex>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

class SParameterData {
  public:
    bool load(const std::string &filepath);
    bool loadBytes(const std::string &bytes, const std::string &filename);
    // Installs an in-memory 2-port response without a file: S21 = the given
    // linear gains at the given frequencies, S11/S12/S22 = 0. Frequencies must
    // be finite and as many as the gains. Interpolation and out-of-band rules
    // are the file path's (linear magnitude between points, edge-held outside).
    bool installGainProfile(const std::vector<double> &freqs_Hz,
                            const std::vector<double> &gains_linear);
    bool loaded() const { return !m_freqs.empty(); }
    // True when installGainProfile() installed a gain-only 2-port: S11/S12/S22 are zero
    // placeholders, not measured reflection data. File and byte loads clear it.
    bool gainProfile() const { return m_gain_profile; }
    TouchstoneOrigin origin() const { return m_origin; }
    const std::string &fileSha256() const { return m_file_sha256; }
    const TouchstoneHeaderMetadata &header() const { return m_header; }
    // Reference impedance declared by the file before renormalising to the 50 ohm system.
    double referenceImpedanceOhm() const { return m_reference_impedance; }
    // Band coverage, port count, reference impedance, provenance, and header metadata.
    TouchstoneFileInfo fileInfo() const;

    int numPorts() const { return m_num_ports; }
    const std::vector<double> &freqs() const { return m_freqs; }
    const std::vector<std::vector<std::complex<double>>> &params() const { return m_params; }
    int paramCount() const { return m_num_ports * m_num_ports; }
    // True when freq_Hz lies inside the file's [first, last] band. Outside it, interpolate()
    // holds the nearest edge value; markOutOfBand() flags such points on component outputs.
    bool inBand(double freq_Hz) const {
        return !m_freqs.empty() && freq_Hz >= m_freqs.front() && freq_Hz <= m_freqs.back();
    }

    std::complex<double> interpolate(double freq_Hz, int param_idx) const;
    // Applies one forward coefficient to a tone: power by |S|^2 in dB and phase by arg(S).
    // Every S-parameter engine uses this, so tone and per-bin phase stay consistent.
    void applyToTone(Spectrum::Tone &tone, int param_idx) const;
    // Adds only the forward coefficient's phase arg(S(freq)) in degrees to a tone, leaving its
    // power unchanged. Used for output-referred nonlinear products whose power already includes
    // the gain.
    void applyPhaseToTone(Spectrum::Tone &tone, int param_idx) const;
    // Sets out.phase_deg[bin] = in->phase_deg[bin] + arg(S(out.frequencies[bin])) in degrees.
    // A missing or short input phase starts from zero. out.frequencies must already be set.
    void applyToBinPhase(const Spectrum *in, Spectrum &out, int param_idx) const;
    // Sets out.out_of_band (per bin) and Tone::out_of_band (per tone) for every frequency outside
    // the file band. Flags already on in carry into out. Uses out.frequencies and out.tones.
    void markOutOfBand(const Spectrum *in, Spectrum &out) const;

    // Exact in-memory state for file-backed snapshots (clipboard): response grid, reference
    // impedance, provenance, and header metadata, independent of the original file.
    nlohmann::json toJson() const;
    // Replaces this state with JSON from toJson(); returns false and leaves the state unchanged
    // when the JSON is malformed.
    bool fromJson(const nlohmann::json &j);

  private:
    bool install(std::optional<TouchstoneData> data, std::string digest,
                 const std::string &filename);
    int m_num_ports = 0;
    double m_reference_impedance = 50.0;
    TouchstoneOrigin m_origin = TouchstoneOrigin::Undeclared;
    TouchstoneHeaderMetadata m_header;
    std::string m_file_sha256;
    bool m_gain_profile = false;
    std::vector<double> m_freqs;
    std::vector<std::vector<std::complex<double>>> m_params;
};