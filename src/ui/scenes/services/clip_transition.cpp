#include "ui/scenes/services/clip_transition.h"

#include "project/clip_address.h"
#include "project/doc_clip.h"
#include "project/song.h"
#include "ui/scenes/bind/ports/clip_facts.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/waveforms.h"
#include "ui/scenes/services/waveform_paint.h"
#include "ui/scenes/timeline/timeline.h"

import std.compat;

import deluge.ui.gfx.color;
import deluge.ui.gfx.grid.clip_transition;
import deluge.ui.gfx.grid.pad_grid;
import deluge.base.numeric.divide;
import deluge.ui.widgets.grid.row_colour;
import deluge.ui.widgets.grid.waveform_collapse;
import deluge.ui.views.grid.note_keyboard;
import deluge.ui.views.waveform.peaks;
import deluge.ui.shell.scene;
import deluge.ui.shell.shell;
import deluge.ui.shell.surfaces;

namespace deluge::ui::scenes::services {

namespace {

constexpr int32_t kMain = 16;
constexpr int32_t kRows = 8;

/// @brief The waveform explode's one divide a frame (legacy's `inverseScale`): the exploded width over the width
///        @p explodedness shows, Q16.
int32_t waveform_width_ratio(int32_t x_width_big, int32_t explodedness) {
	constexpr int64_t kExplodedBig = int64_t{kMain} << 16;
	return static_cast<int32_t>(
	    base::numeric::trunc_div(kExplodedBig << 16, widgets::grid::waveform_explode_width(explodedness, x_width_big)));
}

constexpr uint8_t occupancy_of(gfx::Color c) {
	return c != gfx::Color{} ? 64 : 0;
}

} // namespace

ClipTransition& clip_transition() {
	static ClipTransition player;
	return player;
}

bool transition_refuses(const bind::Ports* ports, const shell::UiEvent& event) {
	if (ports == nullptr || ports->session == nullptr || !ports->session->transitioning()) {
		return false;
	}
	switch (event.kind) {
	case shell::UiEvent::Kind::Pad:
	case shell::UiEvent::Kind::Button:
	case shell::UiEvent::Kind::EncoderButton:
		return event.on;
	case shell::UiEvent::Kind::Encoder:
		return true;
	default:
		return false;
	}
}

void ClipTransition::start(shell::Shell& shell, const ClipTransitionSpec& spec, uint32_t now_ms, Ends ends) {
	spec_ = spec;
	ends_ = ends;
	running_ = true;
	arrived_ = false;
	arrival_due_ = false;
	landing_due_ = false;
	shell.start_tween(shell::ActiveTween{.kind = shell::ActiveTween::Kind::Painted,
	                                     .start_ms = now_ms,
	                                     .duration_ms = spec.duration_ms,
	                                     .param = 0,
	                                     .painter = this,
	                                     .cadence_ms = spec.cadence_ms,
	                                     .then_fade_ms = spec.then_fade_ms});
	// A shell with no grid yet refuses the tween: the transition ends at once, arriving and landing after the next
	// tick, so the UI it holds is let go.
	if (shell.tween_painter() != this) {
		finished(now_ms);
	}
}

bool ClipTransition::outward() const {
	using K = ClipTransitionSpec::Kind;
	switch (spec_.kind) {
	case K::Explode:
	case K::Expand:
	case K::WaveformExpand:
	case K::WaveformExplode:
		return true;
	case K::Implode:
	case K::Collapse:
	case K::WaveformCollapse:
	case K::WaveformImplode:
		return false;
	case K::Shown:
		return true;
	}
	return true;
}

void ClipTransition::paint_progress(int32_t progress, gfx::grid::PadGrid& out) const {
	using K = ClipTransitionSpec::Kind;
	switch (spec_.kind) {
	case K::Explode:
	case K::Implode:
		gfx::grid::explode_margined(spec_.source, progress, spec_.x_start_big, spec_.x_width_big, spec_.y_origin_big,
		                            out);
		break;
	case K::Expand:
	case K::Collapse:
		gfx::grid::clip_collapse(spec_.source, spec_.collapse, progress, out);
		break;
	case K::WaveformExpand:
	case K::WaveformCollapse:
		widgets::grid::waveform_collapse(spec_.waveform, progress, out);
		break;
	case K::WaveformExplode:
	case K::WaveformImplode:
		widgets::grid::waveform_explode(spec_.waveform, progress, spec_.x_start_big,
		                                waveform_width_ratio(spec_.x_width_big, progress), out);
		break;
	case K::Shown:
		for (int32_t y = 0; y < kRows; ++y) {
			const auto& row = spec_.source.pads[y + 1];
			for (int32_t x = 0; x < static_cast<int32_t>(gfx::grid::kMarginedCols); ++x) {
				out.at(x, y) = row[x];
			}
		}
		break;
	}
}

void ClipTransition::paint(uint16_t t, gfx::grid::PadGrid& live) {
	using K = ClipTransitionSpec::Kind;
	// Legacy's waveform implode drew its first frame at the pad timer's first step, leaving the audio clip view up
	// until then; the other implodes cleared the sidebar as they began, as their first frame does.
	if (t == 0 && spec_.kind == K::WaveformImplode) {
		return;
	}
	paint_progress(outward() ? int32_t{t} : 65536 - int32_t{t}, live);
}

void ClipTransition::paint_end(gfx::grid::PadGrid& out) {
	// Legacy's end state, which the fade starts from: an explode or expand fully out, an implode or collapse fully in.
	paint_progress(outward() ? 65536 : 0, out);
	arrive();
}

void ClipTransition::finished(uint32_t /*now_ms*/) {
	// With no fade, the transition arrives and lands at once.
	arrive();
	landing_due_ = true;
}

void ClipTransition::arrive() {
	if (!std::exchange(arrived_, true)) {
		arrival_due_ = true;
	}
}

void ClipTransition::before_tick(shell::Shell& shell, uint32_t now_ms) {
	drop_if_abandoned(shell);
	if (running_ && !arrived_ && spec_.then_fade_ms == 0 && shell.tween_painter() == this
	    && shell.painted_tween_ends_at(now_ms)) {
		arrive();
		deliver();
	}
}

void ClipTransition::drop_if_abandoned(shell::Shell& shell) {
	if (!running_ || landing_due_) {
		return;
	}
	const bool playing = shell.tween_painter() == this;
	if (playing && (ends_.held == nullptr || ends_.held())) {
		return;
	}
	if (playing) {
		shell.stop_tween();
	}
	running_ = false;
	arrival_due_ = false;
}

void ClipTransition::forget(shell::Shell& shell) {
	if (shell.tween_painter() == this) {
		shell.stop_tween();
	}
	*this = ClipTransition{};
}

void ClipTransition::deliver() {
	if (std::exchange(arrival_due_, false) && ends_.arrived != nullptr) {
		ends_.arrived();
	}
	if (std::exchange(landing_due_, false)) {
		running_ = false;
		if (ends_.landed != nullptr) {
			ends_.landed();
		}
	}
}

gfx::grid::MarginedImage instrument_clip_source(
    const std::array<std::array<gfx::Color, gfx::grid::kMarginedCols>, gfx::grid::kMarginedRows>& drawn,
    SourceParts parts) {
	gfx::grid::MarginedImage m;
	for (size_t row = 0; row < gfx::grid::kMarginedRows; ++row) {
		const bool edge = row == 0 || row == gfx::grid::kMarginedRows - 1;
		for (size_t x = 0; x < gfx::grid::kMarginedCols; ++x) {
			const bool sidebar = x >= static_cast<size_t>(kMain);
			const bool on_screen_part = sidebar ? parts.sidebar : parts.pads;
			if (edge ? parts.off_screen : on_screen_part) {
				m.pads[row][x] = drawn[row][x];
				m.occupancy[row][x] = occupancy_of(drawn[row][x]);
			}
		}
	}
	return m;
}

gfx::grid::MarginedImage keyboard_source(const views::grid::NoteKeyboardPads& pads, bool sidebar, uint8_t first_row) {
	gfx::grid::MarginedImage m;
	const size_t columns = sidebar ? gfx::grid::kMarginedCols : static_cast<size_t>(kMain);
	for (size_t y = 0; y < 8; ++y) {
		auto& row = m.pads[first_row + y];
		auto& occupancy = m.occupancy[first_row + y];
		for (size_t x = 0; x < columns; ++x) {
			row[x] = pads.colour[x][y];
			occupancy[x] = x < static_cast<size_t>(kMain) ? 64 : occupancy_of(row[x]);
		}
	}
	return m;
}

std::optional<widgets::grid::WaveformTransition> waveform_source(const bind::Ports& ports, const project::Song& model,
                                                                 project::ClipAddress clip, int32_t to_row) {
	const project::DocClip* const record = model.resolveClip(clip);
	if (ports.clips == nullptr || ports.waveforms == nullptr || record == nullptr) {
		return std::nullopt;
	}
	const std::optional<bind::ClipNavigation> nav = ports.clips->clip_navigation();
	const std::optional<bind::AudioClipFact> fact = ports.clips->audio_clip(clip);
	if (!nav || !fact) {
		return std::nullopt;
	}
	const auto [scroll, zoom] = ports.clips->audio_clip_samples(clip, nav->x_scroll, static_cast<int32_t>(nav->x_zoom));
	const bind::WaveformAddress address{.kind = bind::WaveformAddress::Kind::AUDIO_CLIP, .clip = clip};
	const std::optional<WaveformFrame> frame =
	    read_waveform(*ports.waveforms, address, {.scroll = scroll, .zoom = zoom});
	// The info after the read, which may have widened the waveform's range.
	const std::optional<bind::WaveformInfo> info = ports.waveforms->info(address);
	if (!frame || !info) {
		return std::nullopt;
	}
	widgets::grid::WaveformTransition w;
	for (int32_t x = 0; x < static_cast<int32_t>(w.columns.size()); ++x) {
		const std::optional<views::waveform::Peak> peak = frame->read.column(x).peak();
		if (!peak) {
			continue;
		}
		const views::waveform::Bar bar = views::waveform::bar_of(*peak, frame->centre, frame->span);
		w.columns[x] = {.min24 = bar.bottom,
		                .max24 = bar.top,
		                .brightness = views::waveform::single_row_brightness(*peak, info->max_peak_from_zero),
		                .valid = true};
	}
	w.colour = gfx::Color::from_hue_pastel(widgets::grid::row_hue(record->fields.colour_offset));
	w.reversed = fact->reversed;
	w.to_row = to_row;
	// The first column past the clip's end (`renderAudioClipCollapseAnimation`'s grey start).
	w.grey_start = timeline::divide_round_negative(record->fields.loop_length - nav->x_scroll - 1,
	                                               static_cast<int32_t>(nav->x_zoom))
	               + 1;
	return w;
}

} // namespace deluge::ui::scenes::services
