#include "model/edits/set_tempo.h"

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/restore_tempo.h"
#include "model/edits/reversible_edit.h"
#include "model/song/song.h"
#include "project/song.h"
#include <expected>

namespace deluge::edits {

std::expected<Inverse, Error> SetTempo::apply(Context& ctx) {
	Inverse inverse = make_inverse<RestoreTempo>(ctx.model.transport.samples_per_timer_tick_big);
	// shouldLogAction=false: the inverse is the undo record; the song's own logging records a legacy one.
	ctx.song.setTempoFromNumSamples(time_per_tick_, false);
	return inverse;
}

} // namespace deluge::edits
