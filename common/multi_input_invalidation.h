#pragma once

#include "spectrum.h"

#include <cstddef>
#include <cstdint>

// Track the connected spectra without adding multi-input state to single-input engines.
template <std::size_t N> class MultiInputInvalidation {
  public:
    bool beginUpdate(const Spectrum *const (&inputs)[N], bool &dirty) {
        std::size_t i = 0;
        if (!dirty) {
            for (; i < N; ++i) {
                if (inputs[i] != m_inputs[i] ||
                    (inputs[i] && inputs[i]->generation != m_generations[i]))
                    break;
            }
            if (i == N)
                return false;
        }
        for (i = 0; i < N; ++i) {
            m_inputs[i] = inputs[i];
            m_generations[i] = inputs[i] ? inputs[i]->generation : 0;
        }
        dirty = false;
        return true;
    }

  private:
    const Spectrum *m_inputs[N] = {};
    std::uint64_t m_generations[N] = {};
};
