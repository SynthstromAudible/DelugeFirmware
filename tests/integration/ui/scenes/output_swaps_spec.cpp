/// @file
/// @brief What an output swap shows: a named MIDI track's new channel, driven through the host's TrackEdits as the
///        session's gestures drive it, and each outcome the swaps raise as the presenters show it. The refusals (no
///        channel free, a clip in the arranger or recording) need songs no rig makes; they are pinned at the
///        presenters.
#include "gui/l10n/strings.h"
#include "support/outcome_capture.h"
#include "support/popup_capture.h"
#include "support/session_rig.h"

#include "base/notify/outcome.h"
#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "gui/ui/shell_host/track_edits.h"
#include "model/clip/clip.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/song/song.h"
#include "project/clip_address.h"
#include "support/session_song.h"
#include "ui/scenes/bind/ports/track_edits.h"
#include "util/outcome.h"

#include <cstdint>
#include <string>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

namespace ss = deluge::ui::test::session;
using deluge::project::ClipAddress;
using deluge::ui::scenes::spec::PopupCapture;

/// The rig's MIDI clip.
constexpr int32_t kMidiClip = 5;

ClipAddress clip_at(int32_t index) {
	return ClipAddress{.clip_id = currentSong->live.clips.session_clips[index]->id()};
}

NonAudioInstrument& midi_track() {
	return *static_cast<NonAudioInstrument*>(currentSong->live.clips.session_clips[kMidiClip]->output);
}

/// @return What @p kind with @p payload shows once the presenters have it, one event per line.
std::string shown_for(deluge::base::notify::OutcomeKind kind, deluge::base::notify::Payload payload) {
	PopupCapture capture;
	deluge::outcome::raise(kind, payload);
	uitest::present_outcomes();
	return capture.seen_text();
}

/// @return What a refusal for @p why shows.
std::string refused(deluge::base::notify::Refusal why) {
	return shown_for(deluge::base::notify::OutcomeKind::OutputRefused,
	                 deluge::base::notify::RefusalOutcome{static_cast<uint8_t>(why)});
}

/// @return What a MIDI track's move to @p channel with @p suffix shows.
std::string readout(int16_t channel, char suffix) {
	return shown_for(deluge::base::notify::OutcomeKind::OutputChannelChanged,
	                 deluge::base::notify::ChannelOutcome{.output = 0, .channel = channel, .suffix = suffix});
}

std::string popup_of(deluge::l10n::String text) {
	return std::string{"popup: "} + deluge::l10n::get(text) + "\n";
}

} // namespace

// clang-format off
describe output_swaps("what an output swap shows", $ {
	it("shows a named MIDI track's new channel, as its name covers the channel", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		midi_track().name = "NAMED";
		const int32_t before = midi_track().getChannel();
		PopupCapture capture;
		(void)deluge::gui::shell_host::track_edits().navigate_preset(clip_at(kMidiClip), 1);
		uitest::present_outcomes();
		expect(midi_track().getChannel()).to_equal(before + 1);
		expect(capture.seen_text()).to_equal("popup: " + std::to_string(before + 2) + "\n");
	});

	it("shows nothing for an unnamed MIDI track, whose channel is its name", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		midi_track().name.clear();
		PopupCapture capture;
		(void)deluge::gui::shell_host::track_edits().navigate_preset(clip_at(kMidiClip), 1);
		uitest::present_outcomes();
		expect(capture.seen_text()).to_equal(std::string{});
	});

	it("says no channel is free, the clip is in the arranger, or the clip is recording", _ {
		using deluge::base::notify::Refusal;
		expect(refused(Refusal::NoUnusedChannels)).to_equal(popup_of(deluge::l10n::String::STRING_FOR_NO_UNUSED_CHANNELS));
		expect(refused(Refusal::ClipInArranger))
		    .to_equal(popup_of(deluge::l10n::String::STRING_FOR_CLIP_HAS_INSTANCES_IN_ARRANGER));
		expect(refused(Refusal::ClipRecording)).to_equal(popup_of(deluge::l10n::String::STRING_FOR_CLIP_IS_RECORDING));
	});

	it("reads a channel out with its sub-slot, an MPE zone by name, and the transpose channel", _ {
		expect(readout(2, 'B')).to_equal(std::string{"popup: 3B\n"});
		expect(readout(15, '\0')).to_equal(std::string{"popup: 16\n"});
		expect(readout(MIDI_CHANNEL_MPE_LOWER_ZONE, '\0')).to_equal(std::string{"popup: Lower\n"});
		expect(readout(MIDI_CHANNEL_MPE_UPPER_ZONE, '\0')).to_equal(std::string{"popup: Upper\n"});
		expect(readout(MIDI_CHANNEL_TRANSPOSE, '\0')).to_equal(std::string{"popup: Transpose\n"});
	});

	it("shows a swap's failure as its error", _ {
		expect(shown_for(deluge::base::notify::OutcomeKind::Failed,
		                 deluge::base::notify::FailureOutcome{static_cast<int16_t>(Error::INSUFFICIENT_RAM),
		                                                      deluge::base::notify::Where::OutputSwap, 0}))
		    .to_equal("error: " + std::to_string(static_cast<int>(Error::INSUFFICIENT_RAM)) + "\n");
	});
});
// clang-format on

DELUGE_SPEC(output_swaps_spec, output_swaps)
