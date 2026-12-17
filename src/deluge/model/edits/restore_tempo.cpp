#include "model/edits/restore_tempo.h"

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "project/song.h"
#include <cstdint>
#include <expected>

namespace deluge::edits {

std::expected<Inverse, Error> RestoreTempo::apply(Context& ctx) {
	const uint64_t before = ctx.model.transport.samples_per_timer_tick_big;
	Inverse inverse = make_inverse<RestoreTempo>(before);
	const float old_bpm = playbackHandler.calculateBPM(ctx.song.getTimePerTimerTickFloat());
	ctx.song.setTimePerTimerTick(time_per_big_, false);
	const float new_bpm = playbackHandler.calculateBPM(ctx.song.getTimePerTimerTickFloat());
	if (old_bpm >= 1000 && new_bpm < 1000 && playbackHandler.recording != RecordingMode::ARRANGEMENT) {
		playbackHandler.forceResetPlayPos(&ctx.song);
	}
	return inverse;
}

} // namespace deluge::edits
