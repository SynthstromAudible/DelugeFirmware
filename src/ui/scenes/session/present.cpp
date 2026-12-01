/// @file
/// @brief The session scene's present step: the rows and grid layouts, the grid's launch playhead and main's screens,
///        from the facts.

#include "ui/scenes/session/session_scene.h"

#include "project/device_settings.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/device_reader.h"
#include "ui/views/grid/session_rows.h"
#include "ui/views/oled/session_main.h"
#include "ui/widgets/grid/launch_countdown.h"
#include "ui/widgets/grid/section_pad.h"
#include "ui/widgets/grid/sidebar.h"

#include <format>
#include <string>

namespace deluge::ui::scenes::session {

namespace {

RGB rgb(bind::PadColour c) {
	return RGB{c.r, c.g, c.b};
}

widgets::grid::LaunchStyle launch_style(project::LaunchStyle style) {
	switch (style) {
	case project::LaunchStyle::FILL:
		return widgets::grid::LaunchStyle::Fill;
	case project::LaunchStyle::ONCE:
		return widgets::grid::LaunchStyle::Once;
	default:
		return widgets::grid::LaunchStyle::Default;
	}
}

/// @brief A CV track playing both outputs, and the MPE zones' channels (legacy's `both`,
///        `MIDI_CHANNEL_MPE_LOWER_ZONE` and `MIDI_CHANNEL_MPE_UPPER_ZONE`).
constexpr int32_t kCvBothChannels = 2;
constexpr int32_t kMpeLowerZone = 16;
constexpr int32_t kMpeUpperZone = 17;

/// @brief The texts the present step words, which a view only borrows: they live until the next present.
struct Words {
	std::string tempo;
	std::string song_name;
	std::string root_and_scale;
	std::string track_name;
	std::string info;
	std::string notice;
};

Words& words() {
	static Words w;
	return w;
}

} // namespace

views::grid::SessionRows SessionScene::present_rows() const {
	views::grid::SessionRows d{};
	const bind::SessionFacts* const f = facts();
	if (f == nullptr) {
		return d;
	}
	const auto clips = f->clips();
	const bool any_soloing = f->any_soloing();
	const bool arm_flash = f->arm_flash_on();
	const int32_t scroll = f->rows_scroll();
	for (int32_t y = 0; y < kRows; ++y) {
		const int32_t index = y + scroll;
		if (index < 0 || index >= std::ssize(clips)) {
			continue;
		}
		const bind::SessionClipFact& c = clips[index];
		views::grid::SessionRow row{};
		const bind::RowImage image = f->row_image(c.clip);
		for (size_t x = 0; x < kMainColumns; ++x) {
			row.pads[x] = rgb(image.pads[x]);
		}
		d.rows[y] = row;
		d.sidebar.left[y] = widgets::grid::StatusPad{
		    .active = c.active,
		    .soloing_or_armed_solo = c.soloing || c.armed_to_solo,
		    .armed = c.armed,
		    .armed_for_recording = c.armed_for_recording,
		    .wants_linear_record = c.wants_linear_record,
		    .overdub_clone = c.overdub_clone,
		    .any_soloing = any_soloing,
		    .arm_flash_on = arm_flash,
		    .viewing_record_arming = launch_.arming_view(),
		    .blink_on = launch_.arming_blink_on(),
		    .has_midi_command = c.has_mute_command,
		    .launch = launch_style(c.launch_style),
		};
		d.sidebar.right[y] = widgets::grid::SectionPad{.colour = rgb(f->section(c.section).colour)};
	}
	return d;
}

views::oled::SessionMain SessionScene::present_oled() const {
	Words& w = words();
	const bind::SessionFacts* const f = facts();
	if (f == nullptr) {
		return views::oled::SessionResting{};
	}
	const bind::SessionScreen screen = f->screen();
	// A queued launch's countdown takes the screen while the session plays: in bars or beats with nothing held, as
	// the repeats left with a hold up.
	if (const std::optional<int32_t> remaining = f->launch_countdown(); remaining) {
		const bool holding =
		    held_ || launch_.held_section() || launch_.status_held() || launch_.arming_view() || x_enc_held_;
		if (holding) {
			w.notice = std::format("Loops remaining: {}", screen.repeats_til_launch);
			return views::oled::SessionNotice{.text = w.notice};
		}
		if (*remaining > 0) {
			// Bars past sixteen sixteenths, beats under: legacy's `(n - 1) / 16 + 1` and `(n - 1) / 4 + 1`.
			w.notice = *remaining > 16 ? std::format("Bars Remaining: {}", ((*remaining - 1) >> 4) + 1)
			                           : std::format("Beats Remaining: {}", ((*remaining - 1) >> 2) + 1);
			return views::oled::SessionNotice{.text = w.notice};
		}
	}
	if (screen.resampling_at_loop_end) {
		return views::oled::SessionNotice{.text = "Resampling will end..."};
	}
	if (held_) {
		for (const bind::SessionClipFact& c : f->clips()) {
			if (c.clip != held_->clip) {
				continue;
			}
			w.track_name = c.track_name;
			w.info = c.clip_name.empty() ? std::format("Section {}", c.section + 1)
			                             : std::format("{}: {}", c.section + 1, c.clip_name);
			// An unnamed MIDI or CV track shows its channel in the name's place, the clip line under it as for a named
			// one (legacy's `drawOutputNameFromDetails` jumps into the named branch's drawing).
			if (w.track_name.empty() && !c.audio
			    && (c.kind == project::TrackKind::MIDI_OUT || c.kind == project::TrackKind::CV)) {
				if (c.kind == project::TrackKind::CV) {
					w.track_name = c.channel < kCvBothChannels ? std::format("{}", c.channel + 1) : "1 and 2";
				}
				else if (c.channel < 16) {
					w.track_name = std::format("{}", c.channel + 1);
				}
				else {
					w.track_name = c.channel == kMpeLowerZone   ? "Lower"
					               : c.channel == kMpeUpperZone ? "Upper"
					                                            : "Transpose";
				}
			}
			return views::oled::ClipNameScreen{
			    .type_text = project::track_kind_name(c.audio ? project::TrackKind::AUDIO : c.kind, c.channel),
			    .name = w.track_name,
			    .info = w.info};
		}
	}
	w.tempo = screen.tempo;
	w.song_name = screen.song_name;
	w.root_and_scale = screen.root_and_scale;
	return views::oled::SessionResting{.tempo = w.tempo, .song_name = w.song_name, .root_and_scale = w.root_and_scale};
}

views::grid::SessionGrid SessionScene::present_grid() const {
	views::grid::SessionGrid d{};
	const bind::SessionFacts* const f = facts();
	if (f == nullptr) {
		return d;
	}
	const auto tracks = f->grid_tracks();
	const bool any_soloing = f->any_soloing();
	const bool arm_flash = f->arm_flash_on();
	const int32_t scroll_x = f->grid_scroll_x();
	const int32_t scroll_y = f->grid_scroll_y();
	for (int32_t y = 0; y < kRows; ++y) {
		const int32_t section = (kRows - 1 - y) + scroll_y;
		d.sections[y] = widgets::grid::SectionPad{.colour = rgb(f->section(static_cast<uint8_t>(section)).colour)};
		for (int32_t x = 0; x < kMainColumns; ++x) {
			const int32_t track = x + scroll_x;
			if (track >= std::ssize(tracks)) {
				continue;
			}
			const std::optional<bind::SessionClipFact> c = f->clip_at(tracks[track], static_cast<uint8_t>(section));
			if (!c) {
				continue;
			}
			// The selected clip keeps the pulse's last colour once its pad is up, until another is selected (legacy's
			// `gridSelectedClipRenderedColour`): the pulse steps only while a clip is held.
			const bool pulsing = pulse_clip_ && *pulse_clip_ == c->clip && !launch_.arming_view();
			d.cells[y][x] = widgets::grid::GridCell{
			    .track_hue = c->output_hue,
			    .active = c->active,
			    .soloing = c->soloing || c->armed_to_solo,
			    .armed = c->armed,
			    .arm_flash_on = arm_flash,
			    .arming_view = launch_.arming_view(),
			    .armed_for_recording = c->armed_for_recording,
			    .blink_on = launch_.arming_blink_on(),
			    .wants_linear_record = c->wants_linear_record,
			    .overdub_clone = c->overdub_clone,
			    .any_soloing = any_soloing,
			    .pulse = pulsing ? std::optional{pulse_colour_} : std::nullopt,
			};
		}
	}
	const bind::GridSettings settings = f->grid_settings();
	d.modes = widgets::grid::ModeColumn{.active = grid_mode_, .loop_pads = settings.loop_pads};
	return d;
}

views::grid::Playhead SessionScene::present_playhead() const {
	const auto cursor = bind::read_device<project::FlashCursor>(ports_ != nullptr ? ports_->device : nullptr,
	                                                            project::device_path::kPlayCursor);
	views::grid::Playhead d{
	    .per_row = {},
	    .paint = false,
	    .muted = RGB{},
	    .flash = true, // legacy hands the squares over every frame; the latch flashes only a moved one
	    .fast = cursor == project::FlashCursor::FAST,
	};
	const bind::SessionFacts* const f = facts();
	if (f == nullptr) {
		return d;
	}
	if (const std::optional<int32_t> remaining = f->launch_countdown(); remaining) {
		if (const std::optional<uint8_t> col =
		        widgets::grid::launch_countdown_column(*remaining, f->grid_settings().launch_playhead)) {
			d.per_row[kRows - 1] = widgets::grid::TickSquare{.col = *col};
			d.paint = cursor == project::FlashCursor::SLOW;
		}
	}
	return d;
}

void SessionScene::render_grid(widgets::grid::GridFrame& frame) {
	if (const bind::SessionFacts* f = facts(); f != nullptr && f->grid_layout()) {
		views::grid::session_grid(frame, present_grid());
		// Last, over the whole image, as the driver applies legacy's tick squares on the way out.
		views::grid::playhead(frame, present_playhead(), flashed_ticks_);
		return;
	}
	views::grid::session_rows(frame, present_rows());
}

void SessionScene::render_oled(shell::SurfaceRole role, widgets::oled::OledFrame& frame) {
	if (role != shell::SurfaceRole::Main) {
		return;
	}
	views::oled::session_main(frame, present_oled(), name_scroll_, info_scroll_);
}

} // namespace deluge::ui::scenes::session
