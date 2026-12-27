#pragma once

/// @file
/// @brief A root scene, the view at the bottom of the scene stack, and what it tells the services over it about
///        itself.
///
/// The root views are the session, the arranger, the performance view, the keyboard, the instrument and audio clip
/// views and the automation view. The gold knobs, the global controls and the settings menu act differently over each,
/// and they ask the root its facts at the moment they act, so a fact is never older than the root's own state.

#include "project/clip_address.h"
#include "project/topology/ids.h"
#include "ui/scenes/menu/context.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/shell/scene_stack.h"
#include "ui/widgets/core/input.h"

import std.compat;

namespace deluge::project {
class Song;
}

namespace deluge::ui::scenes {

/// @brief The hold a root scene has under way, as the global controls' gates read it.
enum class RootMode : uint8_t {
	None,        ///< no pad, audition or hold of the view's own is under way
	Auditioning, ///< an audition pad is held, and nothing else of the view's
	Other,       ///< some other hold of the view's own: a note pad, a row drag, a transition
};

/// @brief The view a root answers for where its kind is asked (the menus' context, the view LEDs): its own, or, for the
///        performance and automation views, the one it shows the song or clip of.
enum class RootContext : uint8_t {
	Session,
	Arranger,
	InstrumentClip,
	AudioClip,
	Keyboard,
	Automation,
	Performance,
};

/// @brief What the gold knobs edit while the root is up.
enum class KnobsOn : uint8_t {
	Song, ///< the song's own params
	Clip, ///< the current clip's
};

/// @brief Whose AFFECT ENTIRE the root's answers follow. The model holds each; the reader asks it.
enum class AffectEntireFrom : uint8_t {
	Song,          ///< the song's persistent view
	Clip,          ///< the current instrument clip's (none for an audio clip or no clip)
	KitMenuOrClip, ///< a kit's effects menu when one is open over the view, else the current instrument clip's
	Always,        ///< on: the view edits the whole song (the automation view on the arrangement)
};

/// @brief What a root scene says of itself. The defaults are a plain view's, with no hold under way.
struct RootFacts {
	RootMode mode{RootMode::None};
	/// The view the root answers for.
	RootContext view{RootContext::Session};
	/// What the gold knobs edit.
	KnobsOn knobs{KnobsOn::Song};
	/// Whose AFFECT ENTIRE the view's answers follow.
	AffectEntireFrom affect_entire{AffectEntireFrom::Song};
	/// The performance view: KEYBOARD held refuses SAVE and LOAD, and a mod button is taken whatever the mode.
	bool performance{false};
	/// A clip screen (the clip views, the keyboard, the automation view on a clip): the VU meter is not offered, and
	/// the SYNC_SCALING LED and arm follow the clip on screen.
	bool clip_minder{false};
	/// A timeline (the clip views, the automation view and the arranger): a knob turn that changes a sound's note
	/// tails repaints the view's pads.
	bool timeline{false};
	/// The session or the arranger: a TEMPO press shows no tempo popup.
	bool song_or_arranger{false};
	/// The song's own screen (the session, or the arranger not holding an instance alone): a tempo turn edits the
	/// tempo at once, with no popup first.
	bool song_screen{false};
	/// The automation view's param editor is up: the mod buttons are ignored, the knob indicators left as they are and
	/// every mod LED is off.
	bool automation_editor{false};
	/// The automation view is on the arrangement: mod button 0 still toggles the VU meter in its editor.
	bool automation_on_arranger{false};
	/// How the settings menu SHIFT + SELECT opens greys the view.
	menu::MenuContext::RootGreyout greyout{menu::MenuContext::RootGreyout::Menu};

	bool operator==(const RootFacts&) const = default;
};

/// @brief A scene that is a root view. Every scene that answers `is_root()` derives from this: the services read a
///        root's facts through it.
class RootScene : public shell::Scene {
public:
	[[nodiscard]] bool is_root() const final { return true; }
	/// @brief The view's facts now.
	[[nodiscard]] virtual RootFacts root_facts() const = 0;
	/// @brief Open the view on @p clip (none: the song's view, or the view keeps what it showed) over @p model, before
	///        the stack takes it as the root.
	virtual void open(std::optional<project::ClipAddress> clip, const project::Song* model) = 0;
	/// @return The clip the view shows; none for the song's view.
	[[nodiscard]] virtual std::optional<project::ClipAddress> clip() const = 0;

	/// @name What the host asks of the view
	/// The defaults answer for a view with nothing of its own to say.
	/// @{
	/// @brief The song's clip scroll and zoom changed under the view (an undo): the view takes them.
	virtual void navigation_restored() {}
	/// @return Whether the view's own state refuses an undo or redo now.
	[[nodiscard]] virtual bool refuses_reversion() const { return false; }
	/// @return Whether the view's own state refuses RECORD's toggle of recording now.
	[[nodiscard]] virtual bool refuses_record_toggle() const { return false; }
	/// @return The rows that do not show @p track, which a UI over the view about that track greys; with no track,
	///         the rows the view greys for one it cannot name. None, by default: the view's rows are not tracks.
	[[nodiscard]] virtual uint32_t rows_not_showing([[maybe_unused]] std::optional<project::TrackId> track) const {
		return 0;
	}
	/// @brief Playback ended; @p shown is whether the view was on screen, nothing over it.
	virtual void playback_ended([[maybe_unused]] bool shown) {}
	/// @brief The host drew the whole screen afresh at @p now_ms (a UI over the view closed, a popup ended).
	/// @return Whether the view's screen changed for it, and is to be drawn again.
	virtual bool whole_screen_rendered([[maybe_unused]] uint32_t now_ms) { return false; }
	/// @}

	/// @name The view's part in the host's steps
	/// Each runs where the host takes the step, beside the shell's own lifecycle; the defaults take nothing and do
	/// nothing. A step that changes what shows raises the surfaces' dirt (`base::notify`), and the host wakes the
	/// shell.
	/// @{
	/// @brief The view opens on the current clip: its model writes before the scene opens on it.
	virtual void root_opening() {}
	/// @brief The view's focus came back: it opened, or what was over it closed. After the held buttons are brought to
	///        the hardware's, before the input top resumes.
	virtual void root_focus_regained() {}
	/// @brief A frame while the view takes input: its own steps beside drawing (meters, the tempo readout, a walk).
	virtual void root_frame() {}
	/// @brief Gold knob @p which turned by @p offset, before the knobs take it, whether or not the view takes input.
	/// @return Whether the view took the turn from the knobs.
	virtual bool root_knob_turn_claimed([[maybe_unused]] int32_t which, [[maybe_unused]] int32_t offset) {
		return false;
	}
	/// @brief The knobs took a gold knob's turn while the view takes input.
	virtual void root_knob_turned() {}
	/// @brief Gold knob @p which pushed (@p on) or let go, which the scene's own input left, before the knobs.
	/// @return Whether the view took it from the knobs.
	virtual bool root_knob_push_claimed([[maybe_unused]] uint8_t which, [[maybe_unused]] bool on) { return false; }
	/// @brief A pad at (@p x, @p y), before the scene's own input, whether or not the view takes input.
	/// @return Whether the view took it.
	virtual bool root_pad_claimed([[maybe_unused]] int32_t x, [[maybe_unused]] int32_t y,
	                              [[maybe_unused]] int32_t velocity) {
		return false;
	}
	/// @brief A pad a scene over the view hands it (the menu's), which the view's own claim (`root_pad_claimed`) sees
	///        first, as it sees every pad; any other event as `handle` takes it.
	shell::Result handle_handed(const shell::UiEvent& event, const shell::UiContext& ctx) override {
		if (event.kind == shell::UiEvent::Kind::Pad && root_pad_claimed(event.x, event.y, event.velocity)) {
			return shell::Result{.handled = true};
		}
		return handle(event, ctx);
	}
	/// @brief The view's claims around its own input (`UiContext::reads_board`): a pad, a gold knob's turn or push the
	///        view takes from the knobs, and a button the scene still takes but the global controls do not.
	shell::Result handle_routed(const shell::UiEvent& event, const shell::UiContext& ctx) final {
		if (!ctx.reads_board) {
			return handle(event, ctx);
		}
		switch (event.kind) {
		case shell::UiEvent::Kind::Pad:
			if (root_pad_claimed(event.x, event.y, event.velocity)) {
				return shell::Result{.handled = true};
			}
			break;
		case shell::UiEvent::Kind::Encoder:
			if ((event.encoder == widgets::core::EncoderRole::GoldLower
			     || event.encoder == widgets::core::EncoderRole::GoldUpper)
			    && root_knob_turn_claimed(event.encoder == widgets::core::EncoderRole::GoldLower ? 0 : 1,
			                              event.delta)) {
				return shell::Result{.handled = true};
			}
			break;
		case shell::UiEvent::Kind::EncoderButton: {
			// The scene's own buttons first (the automation param editor's copy, paste and clear), as legacy's view
			// took the press before its tail offered it to the knobs; only a push the scene leaves is asked for.
			shell::Result r = handle(event, ctx);
			if (!r.handled && (event.button == shell::ButtonId::ModEnc0 || event.button == shell::ButtonId::ModEnc1)
			    && root_knob_push_claimed(event.button == shell::ButtonId::ModEnc0 ? 0 : 1, event.on)) {
				r.handled = true;
			}
			return r;
		}
		case shell::UiEvent::Kind::Button: {
			const bool claimed = root_button_claimed(event.button, event.on);
			shell::Result r = handle(event, ctx);
			r.handled = r.handled || claimed;
			return r;
		}
		default:
			break;
		}
		return handle(event, ctx);
	}
	/// @return Whether a tempo encoder turn is the scene's own now, before the global controls' tempo: the host hands
	///        it to the scene's shell as the tempo encoder's detents.
	[[nodiscard]] virtual bool root_takes_tempo_turn() const { return false; }
	/// @brief Button @p b pressed (@p on) or let go while the view takes input, asked before the scene takes it.
	/// @return Whether the view took it whole, so the global controls' arms do not run.
	virtual bool root_button_claimed([[maybe_unused]] shell::ButtonId b, [[maybe_unused]] bool on) { return false; }
	/// @brief Playback began or ended, whether or not the view takes input.
	virtual void root_playback_changed() {}
	/// @}
};

/// @brief The facts of @p stack's root view; a plain view's with no root scene at the bottom.
[[nodiscard]] inline RootFacts root_facts_of(shell::SceneStack& stack) {
	const shell::Scene* const root = stack.root();
	if (root == nullptr || !root->is_root()) {
		return {};
	}
	return static_cast<const RootScene*>(root)->root_facts();
}

/// @brief The root scene of @p kind in @p stack's table, whether or not it is stacked; null for a kind with none.
[[nodiscard]] inline RootScene* root_scene_of(const shell::SceneStack& stack, shell::SceneKind kind) {
	shell::Scene* const scene = stack.registry().find(kind);
	return scene != nullptr && scene->is_root() ? static_cast<RootScene*>(scene) : nullptr;
}

/// @brief Open the root scene of @p kind as @p stack's root: its model writes (`RootScene::root_opening`), the scene
///        opened on @p clip over @p model, then the stack's root replaced with it, or with @p beneath inserted under
///        the scenes open over the root.
/// @return Whether the stack took it; false for a kind with no root scene.
inline bool open_root(shell::SceneStack& stack, shell::SceneKind kind, std::optional<project::ClipAddress> clip,
                      const project::Song* model, bool beneath = false) {
	RootScene* const scene = root_scene_of(stack, kind);
	if (scene == nullptr) {
		return false;
	}
	scene->root_opening();
	scene->open(clip, model);
	const shell::SceneId id{.kind = kind, .arg = 0};
	return beneath ? stack.insert_root(id) : stack.replace_root(id);
}

/// @brief Whether @p stack's root view is the scene that takes input: nothing that takes input is open over it.
[[nodiscard]] inline bool root_takes_input(const shell::SceneStack& stack) {
	return stack.depth() > 0 && stack.scenes()[0]->is_root() && !stack.has_input_scene_above_root();
}

} // namespace deluge::ui::scenes
