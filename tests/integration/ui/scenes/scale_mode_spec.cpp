/// @file
/// @brief Scale mode on an instrument clip: the model's entry, exit and root change keep a pitch on its pad row; the
///        host's clip-screen commands answer what the scene shows.

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "project/clip_address.h"
#include "project/lane_write_scope.h"
#include "support/clip_note_rig.h"
#include "support/instrument_clip_rig.h"
#include "support/note_edit_rig.h"

#include "gui/ui/shell_host/clip_edits.h"
#include "io/midi/midi_transpose.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/scale_mode.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/song/song.h"
#include "music/pitch.h"

#include <cstdint>
#include <optional>

#include "ui/scenes/bind/ports/clip_edits.h"

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "music/key.h"
#include "project/clip_address.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace ne = deluge::ui::test::note_edit;
namespace ic = deluge::ui::test::instrument_clip;
namespace cn = deluge::ui::test::clip_note;
namespace bind = deluge::ui::scenes::bind;

namespace {

/// @return The undo steps logged.
[[nodiscard]] int32_t undo_steps() {
	int32_t n = 0;
	for (const Action* a = actionLogger.firstAction[BEFORE]; a != nullptr; a = a->nextAction) {
		n++;
	}
	return n;
}

/// @return The current clip's address.
[[nodiscard]] deluge::project::ClipAddress current_address() {
	return {.clip_id = currentSong->getCurrentClip()->id()};
}

/// @brief The lowest pad row showing the song's root note, if any.
[[nodiscard]] std::optional<int32_t> root_row(InstrumentClip& clip) {
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		if (deluge::music::same_pitch_class(static_cast<int16_t>(currentSong->project.scale.key.root),
		                                    static_cast<int16_t>(clip.getYNoteFromYDisplay(y, currentSong)))) {
			return y;
		}
	}
	return std::nullopt;
}

} // namespace

// clang-format off
describe scale_mode_group("model/clip scale mode", $ {
	it("leaves scale mode keeping the root note on its pad row, at every scroll", _ {
		ne::Rig rig{ne::SongKind::SYNTH};
		ic::configure(rig, ic::SongKind::SCALE_ACCIDENTALS, false);
		cn::LiveSide live{rig};
		for (int32_t scroll = -6; scroll <= 6; scroll += 3) {
			live.enter();
			auto& clip = *static_cast<InstrumentClip*>(currentSong->getCurrentClip());
			expect(clip.inScaleMode).to_equal(true, "the song starts in scale mode");
			clip.yScroll += scroll;
			const std::optional<int32_t> row = root_row(clip);
			expect(row.has_value()).to_equal(true, "a root note on screen");
			const int32_t pitch = clip.getYNoteFromYDisplay(*row, currentSong);
			const int32_t scroll_before = clip.yScroll;
			const int32_t adjust = deluge::model::exit_scale_mode(clip, *currentSong);
			expect(clip.inScaleMode).to_equal(false);
			expect(clip.yScroll - scroll_before).to_equal(adjust, "the change returned");
			expect(clip.getYNoteFromYDisplay(*row, currentSong)).to_equal(pitch, "the root keeps its row");
		}
	});

	it("enters scale mode keeping a pinned row's pitch, or the root's lowest row, at every scroll", _ {
		ne::Rig rig{ne::SongKind::SYNTH};
		ic::configure(rig, ic::SongKind::SCALE_ACCIDENTALS, false);
		cn::LiveSide live{rig};
		for (int32_t scroll = -6; scroll <= 6; scroll += 3) {
			for (const std::optional<int32_t> pin : {std::optional<int32_t>{5}, std::optional<int32_t>{}}) {
				live.enter();
				auto& clip = *static_cast<InstrumentClip*>(currentSong->getCurrentClip());
				(void)deluge::model::exit_scale_mode(clip, *currentSong);
				clip.yScroll += scroll;
				// The song's root, pinned at a pad row as the keyboard names one, else at its own row.
				const int32_t root = currentSong->project.scale.key.root;
				const std::optional<int32_t> kept = pin ? pin : root_row(clip);
				const int32_t pitch = kept ? clip.getYNoteFromYDisplay(*kept, currentSong) : 0;
				const int32_t steps = undo_steps();
				clip.yScroll = deluge::model::enter_scale_mode(clip, *currentSong, root, pin);
				expect(clip.inScaleMode).to_equal(true);
				expect(undo_steps()).to_equal(steps + 1, "one undo step");
				if (kept) {
					// The pitch's row in the scale (its own, or the nearest for one the scale lacks) lands on the
					// pinned pad row.
					expect(clip.getYVisualFromYNote(pitch, currentSong) - clip.yScroll).to_equal(*kept, "pinned");
				}
			}
		}
	});

	it("moves the key's root keeping the pinned row's pitch, in one undo step", _ {
		ne::Rig rig{ne::SongKind::SYNTH};
		ic::configure(rig, ic::SongKind::SCALE_ACCIDENTALS, false);
		cn::LiveSide live{rig};
		live.enter();
		auto& clip = *static_cast<InstrumentClip*>(currentSong->getCurrentClip());
		const int32_t pitch = clip.getYNoteFromYDisplay(3, currentSong);
		const int32_t steps = undo_steps();
		(void)deluge::model::change_root_note(clip, *currentSong, pitch, 3);
		expect(currentSong->project.scale.key.root % 12).to_equal(pitch % 12);
		expect(undo_steps()).to_equal(steps + 1, "one undo step");
		expect(clip.getYNoteFromYDisplay(3, currentSong)).to_equal(pitch, "the row keeps its pitch");
	});
});

describe scale_mode_host("shell_host ClipEdits scale commands", $ {
	it("answers an entry, a root from a row and a learn with what the scene shows", _ {
		ne::Rig rig{ne::SongKind::SYNTH};
		ic::configure(rig, ic::SongKind::SCALE_ACCIDENTALS, false);
		cn::LiveSide live{rig};
		live.enter();
		auto& clip = *static_cast<InstrumentClip*>(currentSong->getCurrentClip());
		bind::ClipEdits& edits = deluge::gui::shell_host::clip_edits();

		const int32_t pitch = clip.getYNoteFromYDisplay(4, currentSong);
		expect(edits.root_from_row(current_address(), 4)).to_equal(bind::ScaleOutcome{.ran = true, .key = true});
		expect(currentSong->project.scale.key.root % 12).to_equal(pitch % 12, "row 4's pitch the root");

		expect(edits.exit_scale_mode(current_address(), bind::ScalePresentation::ClipScreen)).to_be_true();
		expect(edits.enter_scale_mode(current_address(), bind::ScaleEntry::clip_screen_on(std::nullopt)))
		    .to_equal(bind::ScaleOutcome{.ran = true, .key = true});
		expect(clip.inScaleMode).to_equal(true);

		(void)edits.exit_scale_mode(current_address(), bind::ScalePresentation::ClipScreen);
		expect(edits.learn_user_scale(current_address()))
		    .to_equal(bind::ScaleOutcome{.ran = true, .key = true, .user = true});
		expect(clip.inScaleMode).to_equal(true, "entered first");
		expect(edits.learn_user_scale(current_address())).to_equal(bind::ScaleOutcome{.ran = true, .user = true});

		const deluge::project::ClipAddress other{.clip_id = clip.id() + 1000};
		expect(edits.enter_scale_mode(other, bind::ScaleEntry::clip_screen_on(std::nullopt)))
		    .to_equal(bind::ScaleOutcome{});
		expect(edits.root_from_row(other, 4)).to_equal(bind::ScaleOutcome{});
	});

	it("refuses scale mode on a MIDI clip on the transpose channel while MIDI transpose is chromatic", _ {
		ne::Rig rig{ne::SongKind::MIDI};
		cn::LiveSide live{rig};
		live.enter();
		auto& clip = *static_cast<InstrumentClip*>(currentSong->getCurrentClip());
		auto& midi = *static_cast<NonAudioInstrument*>(clip.output);
		const int32_t channel = midi.getChannel();
		const MIDITransposeControlMethod method = MIDITranspose::controlMethod;
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			midi.setChannel(MIDI_CHANNEL_TRANSPOSE);
		}
		MIDITranspose::controlMethod = MIDITransposeControlMethod::CHROMATIC;
		clip.inScaleMode = false;
		const bind::ScaleOutcome entry = deluge::gui::shell_host::clip_edits().enter_scale_mode(
		    current_address(), bind::ScaleEntry::clip_screen_on(std::nullopt));
		const bool in_scale = clip.inScaleMode;
		MIDITranspose::controlMethod = method;
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			midi.setChannel(channel);
		}
		expect(entry).to_equal(bind::ScaleOutcome{.ran = true, .refused = true});
		expect(in_scale).to_equal(false, "still chromatic");
	});
});
// clang-format on

DELUGE_SPEC(scale_mode_spec, scale_mode_group, scale_mode_host)
