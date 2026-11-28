#pragma once

#include "pfb_channel_view.h"
#include "pfb_channelizer_engine.h"

// The PFB channel view: a bar per channel for all M channels (the active channel is highlighted and
// scrolled into view; a click selects it) above the selected channel's spectrum on an offset axis.
// Every number comes from pfb_view::PfbChannelView; the widget only draws it.
// The overview is in pfb_channel_widget_overview.cpp, the window and the spectrum in
// pfb_channel_widget_spectrum.cpp.
class PFBChannelWidget {
  public:
    explicit PFBChannelWidget(PFBChannelizerEngine &engine);

    void draw(const char *title, bool *p_open = nullptr);

    // The model behind the drawing. draw() refreshes it every frame.
    const pfb_view::PfbChannelView &view() const { return m_view; }
    // The channel whose bar the overview last revealed, or -1 before the first reveal.
    int revealedChannel() const { return m_revealed_channel; }

  private:
    PFBChannelizerEngine &m_engine;
    pfb_view::PfbChannelView m_view;
    // Channel count and active channel at the last reveal; a change reveals the bar again.
    int m_revealed_count = -1;
    int m_revealed_channel = -1;
    // Horizontal scroll of the overview's bar area, as last read from ImGui.
    float m_overview_scroll = 0.0f;

    void drawOverview(float height);
    void drawSpectrum();
};
