#pragma once

#include "pfb_channel_view.h"
#include "pfb_channelizer_engine.h"

// The PFB channel view: a bar per channel for all M channels, which always fit the window width
// (each channel gets an equal slot), above the selected channel's spectrum on an offset axis. The
// active channel is outlined; a click selects a channel. Every number comes from
// pfb_view::PfbChannelView; the widget only draws it.
// The overview is in pfb_channel_widget_overview.cpp, the window and the spectrum in
// pfb_channel_widget_spectrum.cpp.
class PFBChannelWidget {
  public:
    explicit PFBChannelWidget(PFBChannelizerEngine &engine);

    void draw(const char *title, bool *p_open = nullptr);

    // The model behind the drawing. draw() refreshes it every frame.
    const pfb_view::PfbChannelView &view() const { return m_view; }
    // The overview layout used by the last draw, for the fit-to-width check.
    const pfb_view::OverviewLayout &lastOverviewLayout() const { return m_last_layout; }
    // Engine id of the PFB this view draws. The app keys the window title on it.
    int engineId() const { return m_engine.id(); }

  private:
    PFBChannelizerEngine &m_engine;
    pfb_view::PfbChannelView m_view;
    pfb_view::OverviewLayout m_last_layout;

    void drawOverview(float height);
    void drawSpectrum();
};
