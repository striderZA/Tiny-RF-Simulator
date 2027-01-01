#pragma once

#include "node_graph_engine.h"
#include <string>
#include <vector>

class AntennaEngine;

// Shared antenna controls. The inspector owns the persisted role selector and
// dispatches to separate TX/RX surfaces; wiring never selects a surface.
class AntennaWidget {
  public:
    struct Drawn {
        bool tx_badge = false;
        bool rx_badge = false;
        std::string header_line;
        std::vector<std::string> readout_lines;
    };
    const Drawn &lastDrawn() const { return m_drawn; }
    void draw(AntennaEngine &engine, bool rx_surface, bool &param_edited);

  private:
    Drawn m_drawn;
};

class AntennaTxWidget {
  public:
    void draw(AntennaEngine &engine, bool &param_edited) {
        m_surface.draw(engine, false, param_edited);
    }
    const AntennaWidget::Drawn &lastDrawn() const { return m_surface.lastDrawn(); }

  private:
    AntennaWidget m_surface;
};

class AntennaRxWidget {
  public:
    void draw(AntennaEngine &engine, bool &param_edited) {
        m_surface.draw(engine, true, param_edited);
    }
    const AntennaWidget::Drawn &lastDrawn() const { return m_surface.lastDrawn(); }

  private:
    AntennaWidget m_surface;
};
