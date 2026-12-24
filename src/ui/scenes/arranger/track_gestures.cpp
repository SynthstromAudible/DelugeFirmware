/// @file
/// @brief The arranger scene's tracks: an audition pad holds and auditions its track, or makes a new track on an empty
///        row; a held track's type buttons, LOAD, SELECT, SAVE and NAME pad; the vertical turn's row scroll and track
///        move; MIDI learn on the audition pads; RECORD's arming view and, with SAVE held, the stem export.

#include "project/clip_address.h"
#include "project/setting_group.h"
#include "project/topology/ids.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/arranger/arranger_state.h"
#include "ui/scenes/arranger/results.h"

#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "gui/l10n/strings.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/ports/arrangement_edits.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/audio_facts.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/ports/track_audition.h"
#include "ui/scenes/bind/ports/transport.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/services/midi_learn.h"
#include "ui/scenes/services/song_notices.h"
#include "ui/scenes/services/track_notices.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"

import std.compat;

namespace deluge::ui::scenes::arranger {

namespace {

using detail::handled;
using detail::repaint;
using shell::ButtonId;
using shell::Result;
using shell::UiContext;
using shell::UiEvent;

/// @brief The NAME shortcut's pad.
constexpr uint8_t kNameX = 11;
constexpr uint8_t kNameY = 5;

[[nodiscard]] std::optional<project::TrackKind> type_of(ButtonId b) {
	switch (b) {
	case ButtonId::Synth:
		return project::TrackKind::SYNTH;
	case ButtonId::Kit:
		return project::TrackKind::KIT;
	case ButtonId::Midi:
		return project::TrackKind::MIDI_OUT;
	case ButtonId::Cv:
		return project::TrackKind::CV;
	default:
		return std::nullopt;
	}
}

} // namespace

bool ArrangerScene::refuses_record_toggle() const {
	// RECORD's own release ends the record-arming view before the transport takes it, so the view refuses only a
	// toggle from elsewhere (a MIDI command).
	return held_instance_.has_value() || held_track_.has_value()
	       || (launch_.arming_view() && !launch_.arming().record_down()) || x_enc_mode_
	       || (controls_ != nullptr && controls_->holding_save());
}

bool ArrangerScene::stem_export_cancellable() const {
	const std::optional<bind::StemExportProgress> progress =
	    ports_ != nullptr && ports_->audio != nullptr ? ports_->audio->stem_export() : std::nullopt;
	return progress.has_value() && progress->running;
}

bool ArrangerScene::stem_export_running() const {
	return ports_ != nullptr && ports_->audio != nullptr && ports_->audio->stem_export().has_value();
}

void ArrangerScene::begin_track_hold(uint8_t y, uint8_t pad_row, project::TrackId track) {
	held_track_ = HeldTrack{.y = y, .y_pressed = pad_row, .track = track, .named = track, .lit = track};
	blinking_track_.reset();
	names_drawn_ = true;
	landed_names_ = false;
	x_enc_mode_ = false;
	blink_restart_ = true;
	name_scroll_ = {};
	info_scroll_ = {};
	if (bind::TrackAudition* audition = ports_ != nullptr ? ports_->track_audition : nullptr) {
		audition->begin_audition(track);
		audition->point_knobs(track);
	}
}

Result ArrangerScene::audition_pad(uint8_t y, bool on) {
	if (y >= kRows) {
		return handled();
	}
	if (learn_ != nullptr && learn_->active()) {
		// Under MIDI learn the pad learns its track's input; an audio track's pad opens its input's choice instead.
		const bind::ArrangementTrack* const t = rows_[y] ? track_facts(*rows_[y]) : nullptr;
		if (t == nullptr) {
			return handled();
		}
		if (t->kind == project::TrackKind::AUDIO) {
			if (!on || ports_ == nullptr) {
				return repaint();
			}
			learn_->end();
			return open_audio_input(t->track);
		}
		learn_->thing_pressed(services::LearnTarget::instrument_input(std::to_underlying(t->track)), on);
		return repaint();
	}
	if (!on) {
		// The release is compared with the pad last pressed, a track's or an instance's: either hold ends.
		const bool track_row = held_track_ && held_track_->y_pressed == y;
		const bool instance_row = held_instance_ && held_instance_->y_pressed == y;
		if (track_row || instance_row) {
			exit_sub_mode();
		}
		return repaint();
	}
	// X held is a mode of its own: no audition begins or moves meanwhile.
	if (x_enc_mode_) {
		return repaint();
	}
	if (held_track_) {
		end_held_track();
	}
	if (mode() != Mode::None) {
		return repaint();
	}
	if (rows_[y]) {
		begin_track_hold(y, y, *rows_[y]);
		return repaint();
	}
	// An empty row: a new track, acquiring its preset, goes in the place the row stands for (the row below the first
	// track the first place, the row above the last the last); it lands later, auditioned if its pad is still down.
	if (ports_ == nullptr || ports_->track_edits == nullptr || rows_port() == nullptr) {
		return repaint();
	}
	const int32_t y_scroll = rows_port()->navigation().y_scroll;
	// The song's track count, from the ids kept since the last change (a vector of 4-byte ids: no division).
	const auto count = static_cast<int32_t>(known_tracks_.size());
	const int32_t row = std::clamp<int32_t>(y, -y_scroll - 1, count - y_scroll);
	pending_track_ = PendingTrack{.place = std::max(row + y_scroll, 0), .row = row, .pad_row = y};
	(void)ports_->track_edits->create_track(pending_track_->place);
	return repaint();
}

void ArrangerScene::end_hold_for_new_output(bool from_output_changed, bool none_gone) {
	// Only while the view is the one on screen: under a menu or a browser the hold is the UI's.
	const bool on_screen = ports_ == nullptr || ports_->ui == nullptr || ports_->ui->root_current();
	if (!from_output_changed || !none_gone || pending_track_ || !on_screen) {
		return;
	}
	// The knobs' stutter first, then the hold, then MIDI learn.
	if (bind::TrackAudition* const audition = ports_ != nullptr ? ports_->track_audition : nullptr) {
		audition->end_knobs_stutter();
	}
	exit_sub_mode();
	if (learn_ != nullptr && learn_->active()) {
		learn_->end();
	}
}

void ArrangerScene::reconcile_tracks(bool from_output_changed) {
	const std::vector<bind::ArrangementTrack>& tracks = tracks_now();
	const auto changed = [this] {
		// Drawn again at the next tick, as a change to the model under the view is. The raise also has legacy's
		// whole screen rendered, which legacy's landing never asked for: the names it draws outlast that one.
		own_render_pending_ = true;
		base::notify::raise(base::notify::Dirty::Oled);
		base::notify::raise(base::notify::Dirty::GridSidebar);
	};
	std::vector<project::TrackId> added;
	for (const bind::ArrangementTrack& t : tracks) {
		if (std::ranges::find(known_tracks_, t.track) == known_tracks_.end()) {
			added.push_back(t.track);
		}
	}
	std::vector<project::TrackId> gone;
	for (const project::TrackId id : known_tracks_) {
		if (std::ranges::find(tracks, id, &bind::ArrangementTrack::track) == tracks.end()) {
			gone.push_back(id);
		}
	}
	if (added.empty() && gone.empty()) {
		return;
	}
	known_tracks_.clear();
	for (const bind::ArrangementTrack& t : tracks) {
		known_tracks_.push_back(t.track);
	}
	changed();
	end_hold_for_new_output(from_output_changed, gone.empty());
	if (added.size() == 1 && gone.size() == 1) {
		// One track became another (a new type, a preset, a conversion to audio): it takes the other's rows, as they
		// stand, and its hold, auditioned again while the hold is on it.
		std::ranges::replace(rows_, std::optional{gone[0]}, std::optional{added[0]});
		// The host has put the knobs on the new type's, preset's or audio track's clip.
		bind::TrackAudition* const audition = ports_ != nullptr ? ports_->track_audition : nullptr;
		if (held_track_ && held_track_->track == gone[0]) {
			held_track_->track = added[0];
			held_track_->named = added[0];
			held_track_->lit = added[0];
			names_drawn_ = true; // the new type's or preset's names drawn, as its landing draws them
			name_scroll_ = {};
			info_scroll_ = {};
			if (audition != nullptr) {
				audition->begin_audition(added[0]);
			}
		}
		else if (!held_instance_) {
			// Let go before it landed: its type blinks until a hold sets the LEDs again, and over another row's hold
			// its names show until that hold ends.
			blinking_track_ = added[0];
			blink_restart_ = true;
			names_drawn_ = true;
			landed_names_ = held_track_.has_value();
			name_scroll_ = {};
			info_scroll_ = {};
		}
		return;
	}
	const std::optional<PendingTrack> pending = std::exchange(pending_track_, std::nullopt);
	refresh_rows();
	if (!pending || added.size() != 1 || rows_port() == nullptr) {
		return;
	}
	// The new track: auditioned while its pad is down and nothing else holds the view, on the row it was made from.
	// The pad's level is the matrix's: a UI over the view takes the pad's release, which the scene never sees.
	const int32_t row_now = pending->place - rows_port()->navigation().y_scroll;
	const bool pad_down =
	    ports_ != nullptr && ports_->ui != nullptr && ports_->ui->root_pad_held(kAuditionColumn, pending->pad_row);
	if (pad_down && row_now == pending->row && row_now >= 0 && row_now < kRows && mode() == Mode::None
	    && !x_enc_mode_) {
		begin_track_hold(static_cast<uint8_t>(row_now), pending->pad_row, added[0]);
	}
}

void ArrangerScene::held_track_pad(uint8_t x, uint8_t y, bool on) {
	if (!on || x_enc_mode_ || x != kNameX || y != kNameY || !held_track_ || ports_ == nullptr
	    || ports_->root_views == nullptr) {
		return;
	}
	const bind::ArrangementTrack* const t = track_facts(held_track_->track);
	if (t == nullptr || t->kind == project::TrackKind::CV) {
		return;
	}
	// The audition ends with the hold, and its type LED with it, the knobs left on the track; the name's rename opens
	// over the view.
	const project::TrackId track = held_track_->track;
	drop_held_track();
	if (ports_->track_audition != nullptr) {
		ports_->track_audition->end_audition(track);
	}
	ports_->root_views->open_track_name(track);
}

std::optional<Result> ArrangerScene::track_button(const UiEvent& event, const UiContext& ctx) {
	const bool on = event.on;
	if (stem_export_running()) {
		// Only BACK acts while a stem export runs: it offers the export's cancel, until it is cancelled.
		if (event.button == ButtonId::Back && on && stem_export_cancellable() && ports_->root_views != nullptr) {
			ports_->root_views->open_stem_export_cancel();
		}
		return handled();
	}
	if (const std::optional<project::TrackKind> kind = type_of(event.button)) {
		if (on && held_track_ && !x_enc_mode_ && !ctx.shift) {
			const bool browse = ctx.held.has(ButtonId::Load)
			                    && (*kind == project::TrackKind::SYNTH || *kind == project::TrackKind::KIT);
			(void)track_ops_.type_button(held_track_->track, *kind, ctx.held.has(ButtonId::Load));
			if (browse) {
				// The preset browser opens over the view, its audition ended: the hold is over, the knobs left on the
				// track until the view is back.
				drop_held_track();
			}
		}
		return repaint();
	}
	switch (event.button) {
	case ButtonId::Record:
		if (on && controls_ != nullptr && controls_->holding_save()) {
			// With SAVE held: the stem export, refused while a clock runs or something records.
			const bind::Transport* const transport = ports_ != nullptr ? ports_->transport : nullptr;
			if (transport != nullptr
			    && (transport->clocks_active() || transport->recording() != bind::TransportRecording::OFF)) {
				base::notify::notice_string(static_cast<uint16_t>(l10n::String::STRING_FOR_CANT_EXPORT_STEMS));
				return handled();
			}
			else if (ports_ != nullptr && ports_->song_actions != nullptr) {
				ports_->song_actions->start_stem_export();
				// The export took the SAVE hold, as the drum export does: the arranger takes the release from here.
				controls_->end_save_hold();
				return handled();
			}
		}
		else {
			if (launch_.record_button(on, ctx)) {
				// The arming view ended; the transport's RECORD still takes the button.
				Result r = Result::unhandled();
				(void)r.actions.try_push_back(shell::Action{.kind = shell::Action::Kind::RepaintAll});
				return r;
			}
		}
		return std::nullopt;
	case ButtonId::Save:
		if ((held_track_ || held_instance_) && !x_enc_mode_) {
			const project::TrackId track = held_track_ ? held_track_->track : held_instance_->track;
			if (!on || ports_ == nullptr || ports_->track_edits == nullptr) {
				return repaint();
			}
			const std::expected<void, bind::EditRefusal> deleted = ports_->track_edits->delete_track(track);
			services::show_track_refusal(deleted, services::TrackRefusalFrom::Delete);
			if (deleted) {
				drop_held_track();
				held_instance_.reset();
				after_hold(false);
				if (ports_->session_edits != nullptr) {
					ports_->session_edits->focus_clip(std::nullopt);
				}
				refresh_rows();
			}
			return repaint();
		}
		return std::nullopt;
	case ButtonId::SelectEnc:
		if (ctx.shift || ports_ == nullptr) {
			return std::nullopt;
		}
		if (x_enc_mode_) {
			return std::nullopt;
		}
		if (on && held_track_ && ports_->track_edits != nullptr) {
			services::show_track_refusal(ports_->track_edits->convert_track_to_audio(held_track_->track),
			                             services::TrackRefusalFrom::BecomeAudio);
		}
		else if (on && mode() == Mode::None && ports_->root_views != nullptr) {
			ports_->root_views->open_song_menu(); // the song's menu, as the session opens it
		}
		return repaint();
	case ButtonId::Session:
		// SESSION: the session view; with an instance held, its clip moved to the session and held there.
		if (on && !x_enc_mode_ && ports_ != nullptr && ports_->root_views != nullptr) {
			if (mode() == Mode::None) {
				ports_->root_views->to_session();
			}
			else if (held_instance_ && edits() != nullptr) {
				const HeldInstance held = *held_instance_;
				const std::expected<project::ClipAddress, bind::InstanceRefusal> clip =
				    edits()->move_to_session(held.track, held.instance, held.y);
				services::show_instance_refusal(clip);
				if (clip) {
					ports_->root_views->to_session_holding(*clip, held.x, held.y_pressed);
				}
			}
		}
		return handled();
	case ButtonId::Clip:
		// CLIP: the automation view on the arrangement.
		if (on && mode() == Mode::None && !x_enc_mode_ && ports_ != nullptr && ports_->root_views != nullptr) {
			ports_->root_views->to_automation({.from = bind::AutomationEntry::From::ARRANGEMENT});
		}
		return handled();
	case ButtonId::Keyboard:
		// KEYBOARD: the performance view.
		if (on && mode() == Mode::None && !x_enc_mode_ && ports_ != nullptr && ports_->root_views != nullptr) {
			ports_->root_views->to_performance();
		}
		return handled();
	case ButtonId::YEnc:
		return handled(); // the song's screen shows its root note and scale already
	default:
		return std::nullopt;
	}
}

Result ArrangerScene::vertical_turn(int8_t offset, const UiContext& ctx) {
	if (ctx.held.has(ButtonId::YEnc)) {
		if (mode() == Mode::None && !x_enc_mode_ && ports_ != nullptr && ports_->session_edits != nullptr) {
			if (!ports_->session_edits->transpose(offset, ctx.shift)) {
				services::cant_transpose();
			}
		}
		return handled();
	}
	if (x_enc_mode_ || mode() == Mode::Other || rows_port() == nullptr || ports_ == nullptr
	    || ports_->arrangement_scroll == nullptr) {
		return handled();
	}
	bind::ArrangementNavigation nav = rows_port()->navigation();
	const auto count = static_cast<int32_t>(known_tracks_.size());
	if (offset >= 0 ? nav.y_scroll >= count - 1 : nav.y_scroll <= 1 - kRows) {
		return handled();
	}
	// An instance cannot be dragged to another track.
	if (held_instance_) {
		return handled();
	}
	// A held track moves through the song's order a place a detent, and the rows scroll as far as it moved, so it
	// stays under the finger.
	if (held_track_) {
		if (held_track_->y != held_track_->y_pressed || ports_->track_edits == nullptr) {
			return handled();
		}
		const int8_t direction = offset >= 0 ? 1 : -1;
		int8_t moved = 0;
		while (moved != offset && ports_->track_edits->move_track(held_track_->track, direction)) {
			moved = static_cast<int8_t>(moved + direction);
		}
		if (moved == 0) {
			return handled();
		}
		offset = moved;
	}
	nav.y_scroll += offset;
	ports_->arrangement_scroll->set_navigation(nav);
	if (held_track_) {
		ports_->track_edits->track_moves_scrolled(held_track_->track); // its step keeps the scroll for a redo
	}
	refresh_rows();
	return repaint();
}

shell::Result ArrangerScene::open_audio_input(project::TrackId track) {
	menu::MenuContext ctx{};
	ctx.ports = *ports_;
	ctx.model = model_;
	ctx.is_audio_clip = true;
	ctx.addresses.track = project::TrackAddress{.output_id = std::to_underlying(track)};
	context_menu::context_menu_scene().open(ctx);
	context_menu::context_menu_scene().grey_rows(rows_not_showing(track));
	shell::Result r = repaint();
	(void)r.actions.try_push_back(
	    shell::Action{.kind = shell::Action::Kind::Push,
		              .id = shell::SceneId{.kind = context_menu::kContextMenuSceneKind,
		                                   .arg = std::to_underlying(context_menu::DescriptorId::AudioSource)}});
	return r;
}

} // namespace deluge::ui::scenes::arranger
