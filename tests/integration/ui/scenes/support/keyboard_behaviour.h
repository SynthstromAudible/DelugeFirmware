#pragma once
/// @file
/// @brief A harness for the keyboard scene's behaviour: the scene over a fake clip, its note port, its clip edits and
///        its sidebar port, each recording what the scene asked of it, and a player that feeds it pads, turns and
///        buttons the way the shell lowers them.
///
/// The fakes keep the clip's facts the scene reads back (keyboard state, scale mode, root, scale), so a gesture's
/// effect on the next one is the scene's own, not a script's.

#include "project/clip_address.h"
#include "project/drum_type.h"
#include "project/keyboard_state.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "support/popup_capture.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/clip_notes.h"
#include "ui/scenes/bind/ports/error_code.h"
#include "ui/scenes/bind/ports/keyboard_columns.h"
#include "ui/scenes/bind/ports/keyboard_facts.h"
#include "ui/scenes/bind/ports/pad_colour.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/keyboard/keyboard_scene.h"
#include "ui/scenes/profile.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/widgets/core/input.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

import deluge.music.core;

namespace deluge::ui::test::kbd {

namespace bind = deluge::ui::scenes::bind;
namespace project = deluge::project;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

/// @brief The clip on screen and everything the fake ports record about it.
struct World {
	bind::KeyboardClip clip = [] {
		bind::KeyboardClip c{};
		c.clip = project::ClipAddress{.clip_id = 1};
		c.kind = project::TrackKind::SYNTH;
		c.scale_notes = deluge::music::PitchClassSet{0, 2, 4, 5, 7, 9, 11};
		c.root_note = 0;
		c.scale = deluge::music::built_in_scale("major");
		c.kit_rows = 0;
		return c;
	}();
	project::KeyboardState state{};
	bind::KeyboardSettings settings{};
	std::array<uint8_t, 128> none{};

	/// One note start or end the scene asked of the instrument.
	struct NoteEvent {
		bool on = false;
		int32_t note = 0;
		int32_t velocity = 0;
		bind::NoteOnCause cause = bind::NoteOnCause::Press;
		bool operator==(const NoteEvent&) const = default;
	};
	std::vector<NoteEvent> events;
	std::multiset<int32_t> sounding; ///< notes started and not yet ended
	std::vector<int32_t> selected_drums;
	bool auditioning = false;
	bool notes_sound = true; ///< what `note_on` answers

	std::vector<std::string> edits; ///< every clip edit, as text, in order
	int32_t state_writes = 0;       ///< how many times the scene wrote the keyboard state back
	bool accepts_scale = true;      ///< what `set_scale` answers
	std::optional<deluge::music::ScaleChoice> last_scale_set;

	std::vector<uint32_t> mod_wheel; ///< every mod wheel value sent (0-127 in the top byte)
	std::array<bind::SongChord, bind::kSongChordSlots> song_chords{};
	bool offered = true;                                   ///< what `scale_offered` answers
	std::vector<std::pair<uint8_t, int32_t>> macro_cycles; ///< every macro slot kind step asked
	bool overlay_open = false;                             ///< a menu is open over the view: `exit_overlay` closes it
	int32_t overlays_closed = 0;
	bind::DxColumnFacts dx{};
	std::vector<int32_t> dx_toggles;
	std::vector<int32_t> dx_pages;

	/// @return The notes sounding now, sorted, each once.
	[[nodiscard]] std::vector<int32_t> held() const {
		std::set<int32_t> once{sounding.begin(), sounding.end()};
		return {once.begin(), once.end()};
	}
	/// @return The notes started so far, in order.
	[[nodiscard]] std::vector<int32_t> started() const {
		std::vector<int32_t> out;
		for (const NoteEvent& e : events) {
			if (e.on) {
				out.push_back(e.note);
			}
		}
		return out;
	}
	/// @return The velocity of the last start of @p note, or -1.
	[[nodiscard]] int32_t velocity_of(int32_t note) const {
		for (auto it = events.rbegin(); it != events.rend(); ++it) {
			if (it->on && it->note == note) {
				return it->velocity;
			}
		}
		return -1;
	}
};

struct Facts final : bind::KeyboardFacts {
	World& w;
	explicit Facts(World& world) : w(world) {}
	[[nodiscard]] std::optional<bind::KeyboardClip> current() const override { return w.clip; }
	[[nodiscard]] std::optional<project::KeyboardState> keyboard_state(project::ClipAddress) const override {
		return w.state;
	}
	[[nodiscard]] bind::PadColour note_colour(project::ClipAddress, int32_t) const override { return {}; }
	[[nodiscard]] std::span<const uint8_t> highlighted_notes() const override { return w.none; }
	[[nodiscard]] std::span<const uint8_t> norns_notes() const override { return w.none; }
	[[nodiscard]] uint32_t highlights_generation() const override { return 0; }
	[[nodiscard]] bool note_in_open_range(int32_t) const override { return false; }
	[[nodiscard]] bind::KeyboardSettings settings() const override { return w.settings; }
	[[nodiscard]] bind::TickSquare recording_tick_square() const override { return {}; }
	[[nodiscard]] bool note_names_shown() const override { return true; }
};

struct Notes final : bind::ClipNotes {
	World& w;
	explicit Notes(World& world) : w(world) {}
	bind::NoteOnResult note_on(bind::PadNote note, uint8_t velocity, std::array<int16_t, 3>,
	                           bind::NoteOnCause cause) override {
		w.events.push_back({.on = true, .note = note.note, .velocity = velocity, .cause = cause});
		if (w.notes_sound) {
			w.sounding.insert(note.note);
		}
		return {.sounded = w.notes_sound};
	}
	void note_off(bind::PadNote note) override {
		w.events.push_back({.on = false, .note = note.note});
		if (const auto it = w.sounding.find(note.note); it != w.sounding.end()) {
			w.sounding.erase(it);
		}
	}
	void select_drum(bind::PadNote note) override { w.selected_drums.push_back(note.note); }
	void set_auditioning(bool on) override { w.auditioning = on; }
};

struct Edits final : bind::ClipEdits {
	World& w;
	explicit Edits(World& world) : w(world) {}
	bind::ScaleOutcome enter_scale_mode(project::ClipAddress, bind::ScaleEntry entry) override {
		w.clip.in_scale_mode = true;
		if (entry.root_note) {
			w.clip.root_note = static_cast<int8_t>(deluge::music::pitch_class(*entry.root_note));
		}
		w.edits.push_back("enter scale mode");
		return {.ran = true, .key = true};
	}
	bool exit_scale_mode(project::ClipAddress, bind::ScalePresentation) override {
		w.clip.in_scale_mode = false;
		w.edits.push_back("exit scale mode");
		return true;
	}
	bool hold_scale_button(project::ClipAddress) override { return false; }
	void release_scale_button() override {}
	bind::ScaleOutcome root_from_row(project::ClipAddress, uint8_t) override { return {.ran = false}; }
	bind::ScaleOutcome learn_user_scale(project::ClipAddress) override { return {.ran = false}; }
	bool change_root_note(project::ClipAddress, int8_t root) override {
		w.clip.root_note = static_cast<int8_t>(deluge::music::pitch_class(root));
		w.edits.push_back("root " + std::to_string(w.clip.root_note));
		return true;
	}
	bool cycle_scale() override {
		w.edits.push_back("cycle scale");
		return true;
	}
	bool set_scale(deluge::music::ScaleChoice scale) override {
		w.edits.push_back("set scale");
		if (!w.accepts_scale) {
			return false;
		}
		w.clip.scale = scale;
		w.last_scale_set = scale;
		return true;
	}
	bool change_device(project::ClipAddress, project::TrackKind) override { return false; }
	std::expected<bool, bind::ErrorCode> add_kit_row(project::ClipAddress) override {
		w.edits.push_back("add kit row");
		return true;
	}
	void set_affect_entire(project::ClipAddress, bool) override {}
	void toggle_wrap_editing(project::ClipAddress, std::optional<project::RowAddress>) override {}
	void set_on_keyboard(project::ClipAddress, bool) override {}
	void set_on_automation(project::ClipAddress, bool on) override {
		w.clip.on_automation = on;
		w.edits.push_back(on ? "automation view" : "clip view");
	}
	void shift_colour(project::ClipAddress, int32_t offset) override {
		w.clip.colour_offset += offset;
		w.edits.push_back("shift colour " + std::to_string(offset));
	}
	void set_keyboard_state(project::ClipAddress, const project::KeyboardState& state) override {
		w.state = state;
		++w.state_writes;
	}
	std::vector<project::NoteRowAddress>
	quantize(project::ClipAddress, std::optional<std::span<const project::NoteRowAddress>>, int8_t, uint32_t) override {
		return {};
	}
	bool transpose_screen(project::ClipAddress, int32_t, int32_t, int8_t, bool) override { return false; }
	std::expected<bool, bind::ErrorCode> create_drum(project::NoteRowAddress, project::DrumType) override {
		return false;
	}
	std::expected<std::optional<project::NoteRowAddress>, bind::ErrorCode>
	create_drum_row(project::ClipAddress, bind::KitRowEnd, project::DrumType) override {
		return std::nullopt;
	}
	bool delete_kit_row(project::NoteRowAddress) override { return false; }
	bind::RowSweep delete_unused_kit_rows(project::ClipAddress) override { return bind::RowSweep::NotAKit; }
	bool move_kit_row(project::NoteRowAddress, int32_t) override { return false; }
	bool reorder_kit_row(project::NoteRowAddress, project::NoteRowAddress) override { return false; }
	std::expected<std::optional<project::KitRowId>, bind::ErrorCode> flip_drum(project::NoteRowAddress,
	                                                                           int8_t) override {
		return std::nullopt;
	}
	void remove_drum(project::ClipAddress, project::KitRowId) override {}
};

struct Columns final : bind::KeyboardColumns {
	World& w;
	explicit Columns(World& world) : w(world) {}
	void mod_wheel(uint32_t value) override { w.mod_wheel.push_back(value); }
	[[nodiscard]] bind::DxColumnFacts dx() const override { return w.dx; }
	void toggle_dx_operator(int32_t op) override { w.dx_toggles.push_back(op); }
	bool open_dx_page(int32_t op) override {
		w.dx_pages.push_back(op);
		return true;
	}
	[[nodiscard]] bool scale_offered(deluge::music::ScaleChoice) const override { return w.offered; }
	[[nodiscard]] bind::SongChord song_chord(size_t slot) const override { return w.song_chords.at(slot); }
	void set_song_chord(size_t slot, const bind::SongChord& chord) override { w.song_chords.at(slot) = chord; }
	void cycle_macro(uint8_t y, int32_t offset) override { w.macro_cycles.emplace_back(y, offset); }
	bool exit_overlay() override {
		const bool was = w.overlay_open;
		w.overlay_open = false;
		w.overlays_closed += was ? 1 : 0;
		return was;
	}
};

/// @brief Feeds the keyboard scene pads, turns and buttons at a clock it advances, with the shift and the held buttons
///        as the shell's lowering would hand them. The scene is a singleton: a player resets it on the way in and out.
struct Player {
	deluge::ui::shell::ButtonSet held{};
	deluge::ui::widgets::core::PadMask pads{};
	bool shift = false;
	uint32_t now_ms = 1000;

	[[nodiscard]] static deluge::ui::scenes::keyboard::KeyboardScene& scene() {
		return deluge::ui::scenes::keyboard::keyboard_scene();
	}

	/// @brief The scene opened on the clip, as a visit opens it.
	void open() { scene().open(std::nullopt, nullptr); }

	/// @brief Send @p event with the shift and the held buttons as they stand.
	deluge::ui::shell::Result send(const deluge::ui::shell::UiEvent& event) {
		now_ms += 10;
		const deluge::ui::shell::UiContext ctx{held, pads, shift, false, now_ms, deluge::ui::scenes::deluge_profile()};
		return scene().handle(event, ctx);
	}
	void down(uint8_t x, uint8_t y) {
		(void)send({.kind = deluge::ui::shell::UiEvent::Kind::Pad, .x = x, .y = y, .velocity = 64, .on = true});
	}
	void up(uint8_t x, uint8_t y) {
		(void)send({.kind = deluge::ui::shell::UiEvent::Kind::Pad, .x = x, .y = y, .velocity = 0, .on = false});
	}
	void tap(uint8_t x, uint8_t y) {
		down(x, y);
		up(x, y);
	}
	void turn(EncoderRole role, int32_t detents) {
		(void)send({.kind = deluge::ui::shell::UiEvent::Kind::Encoder,
		            .encoder = role,
		            .delta = static_cast<int8_t>(detents)});
	}
	/// @brief A button press (@p on) or release, SHIFT tracked as the shell's lowering does. @return The scene's
	/// answer.
	deluge::ui::shell::Result button(ButtonId b, bool on) {
		held.set(b, on);
		if (b == ButtonId::Shift) {
			shift = on;
		}
		return send({.kind = deluge::ui::shell::UiEvent::Kind::Button, .on = on, .button = b});
	}
	/// @brief A press and release within the hold time.
	void press(ButtonId b) {
		(void)button(b, true);
		(void)button(b, false);
	}
	/// @brief A press, @p ms of holding, and the release.
	void hold(ButtonId b, uint32_t ms) {
		(void)button(b, true);
		now_ms += ms;
		(void)button(b, false);
	}
	/// @brief SELECT turned @p detents with KEYBOARD held: the next layout.
	void cycle_layout(int32_t detents = 1) {
		(void)button(ButtonId::Keyboard, true);
		turn(EncoderRole::Select, detents);
		(void)button(ButtonId::Keyboard, false);
	}
	/// @brief A column's top pad held while HORIZONTAL turns: that column's next function.
	void column_next(uint8_t x, int32_t detents = 1) {
		down(x, 7);
		turn(EncoderRole::Horizontal, detents);
		up(x, 7);
	}
	/// @brief Time passes: the clock moves @p ms.
	void wait(uint32_t ms) { now_ms += ms; }
};

/// @brief The scene over a world of fakes.
struct Harness : Player {
	World w;
	Facts facts{w};
	Notes notes{w};
	Edits edits{w};
	Columns columns{w};
	bind::Ports ports{};
	/// Swallows the popups the scene raises, and keeps them for the examples that ask.
	deluge::ui::scenes::spec::PopupCapture popups{deluge::ui::scenes::spec::PopupCapture::Mode::RECORD};

	/// @param kind The kind of clip on screen; a kit gets @p kit_rows rows.
	explicit Harness(project::TrackKind kind = project::TrackKind::SYNTH, int32_t kit_rows = 0) {
		w.clip.kind = kind;
		w.clip.kit_rows = kit_rows;
		ports.keyboard = &facts;
		ports.clip_notes = &notes;
		ports.clip_edits = &edits;
		ports.keyboard_columns = &columns;
		scene().set_ports(&ports);
		scene().reset();
	}
	Harness(const Harness&) = delete;
	Harness& operator=(const Harness&) = delete;
	~Harness() {
		scene().reset();
		scene().set_ports(nullptr);
	}

	/// @return The popups the user saw since the last call, as `kind: text` lines.
	[[nodiscard]] std::vector<std::string> seen() {
		std::vector<std::string> out;
		for (const auto& e : popups.events()) {
			out.push_back(e.seen());
		}
		popups.clear();
		return out;
	}
};

} // namespace deluge::ui::test::kbd
