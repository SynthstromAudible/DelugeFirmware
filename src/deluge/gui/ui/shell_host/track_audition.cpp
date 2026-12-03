/// @file
/// @brief The host's `TrackAudition`: a track auditioned from its arrangement row as the arranger's audition pad does
///        it, which calls the same functions, so each has one copy.

#include "gui/ui/shell_host/shell_host.h"

#include "gui/views/arranger_view.h"
#include "gui/views/view.h"
#include "model/lane_owner.h"
#include "model/output.h"
#include "model/song/song.h"
#include "ui/scenes/bind/ports/track_audition.h"

namespace deluge::gui::shell_host {

namespace {

class HostTrackAudition final : public ui::scenes::bind::TrackAudition {
public:
	void begin_audition(project::TrackId track) override { begin_track_audition(track); }
	void end_audition(project::TrackId track) override { end_track_audition(track); }
	void point_knobs(project::TrackId track) override { point_knobs_at_track(track); }
};

} // namespace

void begin_track_audition(project::TrackId track) {
	if (::Output* output = output_for(track)) {
		arrangerView.beginAudition(output);
	}
}

void end_track_audition(project::TrackId track) {
	if (::Output* output = output_for(track)) {
		arrangerView.endAudition(output);
	}
}

void point_knobs_at_track(project::TrackId track) {
	::Output* const output = output_for(track);
	if (output == nullptr) {
		return;
	}
	if (output->getActiveClip() != nullptr) {
		view.setActiveModControllableTimelineCounter(output->getActiveClip());
	}
	else {
		view.setActiveModControllableWithoutTimelineCounter(model::owner_of(*output),
		                                                    output->getParamManager(currentSong));
	}
}

ui::scenes::bind::TrackAudition& track_audition() {
	static constinit HostTrackAudition audition;
	return audition;
}

} // namespace deluge::gui::shell_host
