#pragma once
#include "base/notify/dirty_set.h"

/// @brief Which of the ports' redraw calls a drained DirtySet requires.
struct PortsRedraw {
	bool main_rows = false, sidebar_rows = false, oled = false;
};

/// @brief Map a drained DirtySet to the ports' redraw calls it implies.
/// @param d The drained dirty set to inspect.
/// @return Which redraw calls to make.
PortsRedraw ports_redraw_for(const deluge::base::notify::DirtySet& d);

/// @brief What a drained DirtySet changes before anything is redrawn for it: the drum each kit's MIDI input selected,
///        the row colours of the root that draws an instrument clip's rows, and MIDI follow's feedback for a clip made
///        its output's active one as the song played. `drain_notifications` runs it first; a test that drains the
///        ports' consumer itself runs it too, so its pass is the device's.
/// @param d The drained dirty set.
void apply_drained_facts(const deluge::base::notify::DirtySet& d);

/// @brief Drain the global DirtySet for the ports and make the redraw calls it implies.
///        Notices are the shell's: it shows them while one of its hosts is the current UI.
///
/// Run by the app's "pending UI" job (`deluge::app::register_pending_ui_job`). [task]
void drain_notifications();
