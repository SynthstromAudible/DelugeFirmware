#pragma once

/// @file
/// @brief A clip's transition to or from its view, played on the shell: an explode or implode, an instrument clip's
///        rows expanding out of or collapsing into the session, or the waveform's, each with the fade legacy ran
///        after it.

#include "project/clip_address.h"
#include "project/song.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/shell/scene.h"
#include "ui/shell/surfaces.h"

import std.compat;

import deluge.ui.gfx.color;
import deluge.ui.gfx.grid.clip_transition;
import deluge.ui.gfx.grid.pad_grid;
import deluge.ui.widgets.grid.waveform_collapse;
import deluge.ui.views.grid.note_keyboard;

namespace deluge::ui::shell {
class Shell;
}

namespace deluge::ui::scenes::services {

/// @brief Milliseconds: the fade toward the live pads that follows an implode or a collapse
///        (`origin/main:src/deluge/hid/led/pad_leds.cpp`'s `recordTransitionBegin(130)`).
inline constexpr uint32_t kTransitionFadeMs = 130;

/// @brief What a clip transition shows: which family, where it goes from and to, and what it captured.
struct ClipTransitionSpec {
	enum class Kind : uint8_t {
		Explode,          ///< a clip's pad into its view
		Implode,          ///< its view back into the pad
		Expand,           ///< an instrument clip's rows out of its session row
		Collapse,         ///< its rows back into the session row
		WaveformExpand,   ///< the waveform out of its session row
		WaveformCollapse, ///< the waveform back into it
		WaveformExplode,  ///< the waveform out of its pad
		WaveformImplode,  ///< the waveform back into its pad
		Shown,            ///< no movement: the pads shown (`source`, margined rows 1 to 8), which its fade starts from
	};
	Kind kind = Kind::Explode;
	gfx::grid::MarginedImage source{};            ///< the image the frames move (not the waveform kinds)
	gfx::grid::ClipCollapse collapse{};           ///< Expand / Collapse
	widgets::grid::WaveformTransition waveform{}; ///< the waveform kinds
	int32_t x_start_big = 0;                      ///< Q16.16 squares: the explode's origin column
	int32_t x_width_big = 1 << 16;                ///< Q16.16 squares: the clip's width there
	int32_t y_origin_big = 0;                     ///< Q16.16 squares: the explode's origin row
	uint32_t duration_ms = 200;                   ///< `kClipCollapseSpeed`
	uint32_t cadence_ms = 35;                     ///< the step legacy's pad timer re-armed at
	uint32_t then_fade_ms = 0;                    ///< the fade after it toward the live pads; 0 for none
};

/// @brief Plays one clip transition on the shell at a time, and says when it has arrived and when it has landed.
///
/// The host hears both from `before_tick()` or `deliver()`, around the shell's tick, never from inside it: arriving
/// changes the root UI. A transition with no fade arrives before the tick that ends it, so that tick draws the view it
/// arrives in, as legacy's last step did; one with a fade arrives after the tick that starts the fade.
class ClipTransition final : public shell::TweenPainter {
public:
	/// @brief What the host does at a transition's ends.
	struct Ends {
		void (*arrived)() = nullptr; ///< the moving part has ended: the view it goes to takes the pads, under the fade
		void (*landed)() = nullptr;  ///< the fade (if any) has ended too
		bool (*held)() = nullptr;    ///< whether the host still waits for it (null: always)
	};
	/// @brief Start @p spec on @p shell at @p now_ms, the shell's clock when it was asked for (its steps count from
	///        there, as legacy's pad timer counted from the press); @p ends says what to do as it arrives and lands.
	void start(shell::Shell& shell, const ClipTransitionSpec& spec, uint32_t now_ms, Ends ends);
	/// @brief Before @p shell ticks at @p now_ms: drop the transition if it is abandoned (`drop_if_abandoned`), and
	///        tell the host of the arrival of one with no fade that the tick ends.
	void before_tick(shell::Shell& shell, uint32_t now_ms);
	/// @brief Tell the host what the last tick reached: the arrival, then the landing.
	void deliver();
	/// @brief Drop the transition, telling the host nothing, if the host no longer waits for it or @p shell no longer
	///        plays it: as legacy's animation ended, its end never run, once its UI mode was cleared.
	void drop_if_abandoned(shell::Shell& shell);
	/// @return Whether a transition (or its fade) is playing, until its landing is delivered.
	[[nodiscard]] bool running() const { return running_; }
	/// @return The last transition's spec, kept after it ends as legacy's pad driver kept its animation's set-up and
	///         its transition store.
	[[nodiscard]] const ClipTransitionSpec& spec() const { return spec_; }
	/// @brief The player as a boot finds it: nothing playing on @p shell, no image kept.
	void forget(shell::Shell& shell);
	void paint(uint16_t t, gfx::grid::PadGrid& live) override;
	void paint_end(gfx::grid::PadGrid& out) override;
	void finished(uint32_t now_ms) override;

private:
	/// @brief The frame at legacy's raw progress @p progress, Q16 0..65536 (explodedness, or expandedness).
	void paint_progress(int32_t progress, gfx::grid::PadGrid& out) const;
	/// @return Whether the kind runs outward (its progress rises with time) rather than inward.
	[[nodiscard]] bool outward() const;

	/// @brief Queue the arrival, once.
	void arrive();

	ClipTransitionSpec spec_{};
	Ends ends_{};
	bool running_ = false;
	bool arrived_ = false;     ///< the arrival has been queued
	bool arrival_due_ = false; ///< queued, not yet delivered
	bool landing_due_ = false;
};

/// @brief The one transition player.
[[nodiscard]] ClipTransition& clip_transition();

/// @return Whether a clip transition holds the UI against @p event, as the session's facts (@p ports) tell: legacy's
///         transition modes refused every press and turn, while a release still ends what its press began.
[[nodiscard]] bool transition_refuses(const bind::Ports* ports, const shell::UiEvent& event);

/// @brief Which parts of a clip view's transition image a transition takes.
struct SourceParts {
	bool pads = true;        ///< the main columns of the screen's rows
	bool sidebar = false;    ///< the mute and audition columns of the screen's rows
	bool off_screen = false; ///< the rows just off the screen (margined rows 0 and 9), every column
};

/// @brief An instrument clip view's transition image (`InstrumentClipScene::transition_image_on`) as a transition
///        moves it: the parts taken, occupancy 64 where lit.
[[nodiscard]] gfx::grid::MarginedImage instrument_clip_source(
    const std::array<std::array<gfx::Color, gfx::grid::kMarginedCols>, gfx::grid::kMarginedRows>& drawn,
    SourceParts parts);

/// @brief The keyboard's pads as a transition moves them, from margined row @p first_row (1 for an explode, 0 for an
///        expand): occupancy 64 on every main pad, and on a sidebar pad where it is lit; the sidebar only when
///        @p sidebar.
[[nodiscard]] gfx::grid::MarginedImage keyboard_source(const views::grid::NoteKeyboardPads& pads, bool sidebar,
                                                       uint8_t first_row);

/// @brief The audio clip @p clip's waveform as its transitions move it: the columns its view shows at the clip
///        navigation's scroll and zoom, scaled as the view scales them, collapsing onto @p to_row
///        (`setupAudioClipCollapseOrExplodeAnimation`).
/// @return The waveform; none where the clip has no sample, which the session enters and leaves with no transition.
[[nodiscard]] std::optional<widgets::grid::WaveformTransition>
waveform_source(const bind::Ports& ports, const project::Song& model, project::ClipAddress clip, int32_t to_row);

} // namespace deluge::ui::scenes::services
