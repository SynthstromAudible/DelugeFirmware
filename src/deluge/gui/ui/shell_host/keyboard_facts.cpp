/// @file
/// @brief The host's `KeyboardFacts`, and the keyboard's note colours, incoming-note highlights and recording tick
///        square, which the legacy keyboard reads from here too, so each has one copy.

#include "gui/ui/shell_host/keyboard_facts.h"
#include "board_layout.hpp"
#include "gui/ui/shell_host/shell_host.h"

#include "gui/ui/shell_runtime.h"

#include "base/notify/dirty_set.h"

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "gui/views/keyboard_root.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/instrument.h"
#include "model/note/note_row.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "music/key.h"
#include "music/pitch.h"
#include "music/pitch_class_set.h"
#include "music/western/spelling.h"
#include "playback/playback_handler.h"
#include "project/clip_address.h"
#include "project/keyboard_state.h"
#include "project/track_kind.h"
#include "storage/flash_storage.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/scenes/bind/ports/keyboard_facts.h"
#include "util/sound_menu_open.h"
#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace deluge::gui::shell_host {

/// @brief The notes the keyboard can show: twelve octaves.
constexpr int32_t kHighestKeyboardNote = deluge::music::octave_steps(12);

static_assert(kHighestKeyboardNote == 144, "keyboard_facts.h names the highlight arrays' size");

namespace {

using deluge::ui::scenes::bind::KeyboardClip;
using deluge::ui::scenes::bind::TickSquare;

/// @brief The notes incoming MIDI lights, and the norns layout's, by note code.
struct Highlights {
	std::array<uint8_t, kHighestKeyboardNote> highlighted{};
	std::array<uint8_t, kHighestKeyboardNote> norns{};
	uint32_t generation = 0;
};

Highlights& highlights() {
	static constinit Highlights h;
	return h;
}

InstrumentClip* instrument_clip_at(project::ClipAddress address) {
	::Clip* found = currentSong != nullptr ? currentSong->clipForId(address.clip_id) : nullptr;
	return found != nullptr && found->type == ClipType::INSTRUMENT ? static_cast<InstrumentClip*>(found) : nullptr;
}

project::TrackKind kind_of(OutputType type) {
	switch (type) {
	case OutputType::KIT:
		return project::TrackKind::KIT;
	case OutputType::MIDI_OUT:
		return project::TrackKind::MIDI_OUT;
	case OutputType::CV:
		return project::TrackKind::CV;
	case OutputType::AUDIO:
		return project::TrackKind::AUDIO;
	default:
		return project::TrackKind::SYNTH;
	}
}

/// @brief Writes one highlight, which the scene reads through the generation, and redraws the keyboard's pads while it
///        is the root: under any other view a highlight draws nothing.
void set_highlight(std::array<uint8_t, kHighestKeyboardNote>& notes, int32_t note, uint8_t value) {
	if (note < 0 || note >= static_cast<int32_t>(notes.size())) {
		return;
	}
	notes[note] = value;
	++highlights().generation;
	if (getRootUI() == &keyboardScreen) {
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
		deluge::gui::ui::ShellRuntime::armTickSoon();
	}
}

class HostKeyboardFacts final : public deluge::ui::scenes::bind::KeyboardFacts {
public:
	[[nodiscard]] std::optional<KeyboardClip> current() const override {
		::Clip* clip = currentSong != nullptr ? currentSong->getCurrentClip() : nullptr;
		if (clip == nullptr || clip->type != ClipType::INSTRUMENT || clip->output == nullptr) {
			return std::nullopt;
		}
		auto& ic = *static_cast<InstrumentClip*>(clip);
		auto& instrument = *static_cast<Instrument*>(clip->output);
		const auto& key = currentSong->project.scale.key;
		return KeyboardClip{
		    .clip = {.clip_id = ic.id()},
		    .kind = kind_of(instrument.type),
		    .in_scale_mode = ic.inScaleMode,
		    .scale_notes = key.mode,
		    .root_note = static_cast<int8_t>(key.root % kOctaveSize),
		    .default_velocity = instrument.defaultVelocity,
		    .kit_rows = static_cast<int32_t>(ic.noteRows.size()),
		    .active_on_instrument = instrument.getActiveClip() == clip,
		    .affect_entire = ic.affectEntire,
		    .colour_offset = ic.colourOffset(),
		    .scale = key.scale_choice(),
		    .spelling = deluge::music::western::spelling_of(key),
		    .on_automation = ic.onAutomationClipView,
		};
	}

	[[nodiscard]] std::optional<project::KeyboardState> keyboard_state(project::ClipAddress clip) const override {
		InstrumentClip* ic = instrument_clip_at(clip);
		if (ic == nullptr) {
			return std::nullopt;
		}
		return ic->keyboardState;
	}

	[[nodiscard]] deluge::ui::scenes::bind::PadColour note_colour(project::ClipAddress clip,
	                                                              int32_t note) const override {
		InstrumentClip* ic = instrument_clip_at(clip);
		if (ic == nullptr) {
			return {};
		}
		const RGB c = keyboard_note_colour(*ic, note);
		return {.r = c.r, .g = c.g, .b = c.b};
	}

	[[nodiscard]] std::span<const uint8_t> highlighted_notes() const override { return highlights().highlighted; }
	[[nodiscard]] std::span<const uint8_t> norns_notes() const override { return highlights().norns; }
	[[nodiscard]] uint32_t highlights_generation() const override { return highlights().generation; }

	[[nodiscard]] bool note_in_open_range(int32_t note) const override {
		return deluge::gui::ui::rangeDependentMenuOpen() && deluge::gui::ui::noteWithinCurrentRange(note);
	}

	[[nodiscard]] deluge::ui::scenes::bind::KeyboardSettings settings() const override {
		const auto on = [](RuntimeFeatureSettingType t) {
			return runtimeFeatureSettings.get(t) == RuntimeFeatureStateToggle::On;
		};
		return {.highlight_incoming_notes = on(RuntimeFeatureSettingType::HighlightIncomingNotes),
		        .sidebar_menu_exit = on(RuntimeFeatureSettingType::EnableKeyboardViewSidebarMenuExit),
		        .velocity_glide = FlashStorage::keyboardFunctionsVelocityGlide,
		        .modwheel_glide = FlashStorage::keyboardFunctionsModwheelGlide,
		        .default_velocity = FlashStorage::defaultVelocity,
		        .norns_layout = on(RuntimeFeatureSettingType::DisplayNornsLayout),
		        .chord_layouts = on(RuntimeFeatureSettingType::DisplayChordKeyboard)};
	}

	[[nodiscard]] bool note_names_shown() const override { return getCurrentUI()->toClipMinder() != nullptr; }

	[[nodiscard]] TickSquare recording_tick_square() const override {
		::Clip* clip = currentSong != nullptr ? currentSong->getCurrentClip() : nullptr;
		return clip != nullptr ? keyboard_tick_square(*clip) : TickSquare{};
	}
};

} // namespace

RGB keyboard_note_colour(InstrumentClip& clip, int32_t note) {
	int8_t colour_offset = 0;
	// A kit row's colour is offset by the row's own.
	if (clip.output != nullptr && clip.output->type == OutputType::KIT && note >= 0
	    && note < static_cast<int32_t>(clip.noteRows.size())) {
		colour_offset = clip.noteRows[note].getColourOffset(&clip);
	}
	return clip.getMainColourFromY(note, colour_offset);
}

TickSquare keyboard_tick_square(::Clip& clip) {
	if (!playbackHandler.isEitherClockActive() || !playbackHandler.isCurrentlyRecording()
	    || !currentSong->isClipActive(&clip) || currentUIMode == UI_MODE_EXPLODE_ANIMATION
	    || currentUIMode == UI_MODE_IMPLODE_ANIMATION || playbackHandler.ticksLeftInCountIn) {
		return {};
	}
	const int64_t square = static_cast<int64_t>(
	    (uint64_t)(clip.lastProcessedPos + playbackHandler.getNumSwungTicksInSinceLastActionedSwungTick())
	    * kDisplayWidth / clip.loopLength());
	return {.x = square < 0 || square >= kDisplayWidth ? uint8_t{255} : static_cast<uint8_t>(square),
	        .linear = clip.getCurrentlyRecordingLinearly()};
}

void highlight_incoming_note(int32_t note, uint8_t value) {
	set_highlight(highlights().highlighted, note, value);
}

void light_norns_note(int32_t note, uint8_t value) {
	set_highlight(highlights().norns, note, value);
}

std::span<uint8_t, kHighestKeyboardNote> incoming_note_highlights() {
	return highlights().highlighted;
}

std::span<uint8_t, kHighestKeyboardNote> norns_note_highlights() {
	return highlights().norns;
}

const deluge::ui::scenes::bind::KeyboardFacts& keyboard_facts() {
	static constinit HostKeyboardFacts facts;
	return facts;
}

} // namespace deluge::gui::shell_host
