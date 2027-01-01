#pragma once

#include "component_interface.h"

namespace graph_link_detail {
// An RX antenna input takes EIRP from a generator or from a TX antenna's
// radiated output; any other source is refused.
inline bool antennaEirpSourceAllowed(const IComponentEngine *source) {
    return source && (source->type_name() == "generator" ||
                      (source->type_name() == "antenna" && source->antennaRole() == 0));
}
} // namespace graph_link_detail

inline bool graphLinkAllowed(const IComponentEngine *source, const IComponentEngine *target,
                             int start_pin, int end_pin) {
    if (target && target->type_name() == "antenna" && target->antennaRole() == 1)
        return graph_link_detail::antennaEirpSourceAllowed(source) &&
               source->outputPinId(0) == start_pin && target->inputPinId(0) == end_pin;
    if (!target || target->type_name() != "pfb")
        return true;
    return source && source->type_name() == "adc" && source->outputPinId(0) == start_pin &&
           target->inputPinId(0) == end_pin;
}
