#pragma once

#include "spectrum.h"
#include <cstdint>

// Absolute-frequency display copy of a channel-relative spectrum.
//
// The Spectrum Analyzer registers one translation per probed PFB channel
// output, so the display object's address and identity stay stable while the
// render and readout caches keyed on them live. The copy is rebuilt only when
// the source generation or the channel centre changes, and its generation
// token advances with either, so those caches never serve a stale frame.
class ChannelSpectrumTranslation {
  public:
    const Spectrum &translate(const Spectrum &source, double centre_Hz) {
        const bool unchanged =
            m_initialized && source.generation == m_source_generation && centre_Hz == m_centre_Hz;
        if (unchanged)
            return m_display;

        m_display = source; // assignment keeps this object's SpectrumIdentity
        for (double &frequency : m_display.frequencies)
            frequency += centre_Hz;
        for (auto &tone : m_display.tones)
            tone.freq_Hz += centre_Hz;
        m_display.generation = Spectrum::nextGeneration();
        m_source_generation = source.generation;
        m_centre_Hz = centre_Hz;
        m_initialized = true;
        return m_display;
    }

  private:
    Spectrum m_display;
    uint64_t m_source_generation = 0;
    double m_centre_Hz = 0.0;
    bool m_initialized = false;
};
