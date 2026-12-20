/// @file
/// @brief The song's clip navigation as a timeline, and the zoom a clip's arrival makes.

#include "gui/ui/shell_host/song_clip_timeline.h"

#include "definitions_cxx.hpp"
#include "gui/views/instrument_clip_root.h"
#include "model/song/song.h"
#include "model/song/song_view_state.h"
#include "ui/scenes/timeline/timeline.h"

namespace deluge::gui::shell_host {

deluge::ui::scenes::timeline::TimelineState song_clip_timeline() {
	deluge::ui::scenes::timeline::TimelineState out;
	const PersistentViewState& view = currentSong->persistentView;
	out.adopt({.x_scroll = view.xScroll[NAVIGATION_CLIP],
	           .x_zoom = view.xZoom[NAVIGATION_CLIP],
	           .triplets_on = view.tripletsOn,
	           .triplets_level = view.tripletsLevel});
	return out;
}

bool clip_arrival_zoom(bool in_only) {
	// The clip navigation zoomed as the instrument clip view zooms it; the clip scenes slide their own grids there.
	return instrumentClipZoomToMax(in_only);
}

} // namespace deluge::gui::shell_host
