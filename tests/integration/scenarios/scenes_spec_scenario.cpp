/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

/// @file
/// @brief One scenes spec file (`SCENES_SPEC`, its id under tests/integration/ui/scenes) run once, from the app-init
/// hook, so before boot installs a root UI, on the card `SCENES_SPEC_CARD` names. Prints `SCENES-SPEC <id> exit=<n>`;
/// fails when the file's entry returned non-zero. `SCENES_SPEC=--list` prints every id as `SCENES-SPEC-ID <id>` and
/// exits.

#include "processing/players/clip_player.h"
#include "processing/players/row_player.h"
#include "scenarios/support/scenario_declare.h"

#include "entries.h"

#include "app/hosts.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/song/song.h"
#include "model/topology/topology_publication.h"
#include "model/topology/track_plays.h"
#include "model/topology/track_table.h"
#include "playback/move_section.h"
#include "processing/engines/audio_engine.h"
#include "project/lane_write_scope.h"
#include "util/render_model_writes.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <execinfo.h>
#include <optional>
#include <string>
#include <vector>
import deluge.ui.shell.shell;

namespace {

/// The callers of lane or record writes made in no LaneWriteScope, by the first frames of their stacks, while a file
/// runs.
struct UnscopedWrites {
	static constexpr int kFrames = 24;
	static constexpr std::size_t kMaxSites = 40;
	std::vector<std::array<void*, kFrames>> sites;
};

UnscopedWrites& unscoped_writes() {
	static UnscopedWrites writes;
	return writes;
}

UnscopedWrites& unscoped_record_write_sites() {
	static UnscopedWrites writes;
	return writes;
}

void note_site(UnscopedWrites& writes) {
	std::array<void*, UnscopedWrites::kFrames + 3> frames{};
	const int n = backtrace(frames.data(), static_cast<int>(frames.size()));
	std::array<void*, UnscopedWrites::kFrames> site{};
	for (int i = 3; i < n && i - 3 < UnscopedWrites::kFrames; ++i) {
		site[static_cast<std::size_t>(i - 3)] = frames[static_cast<std::size_t>(i)];
	}
	for (const auto& known : writes.sites) {
		if (known == site) {
			return;
		}
	}
	if (writes.sites.size() < UnscopedWrites::kMaxSites) {
		writes.sites.push_back(site);
	}
}

void note_unscoped_write() {
	note_site(unscoped_writes());
}

void note_unscoped_record_write() {
	note_site(unscoped_record_write_sites());
}

UnscopedWrites& unheld_record_edit_sites() {
	static UnscopedWrites writes;
	return writes;
}

void note_unheld_record_edit() {
	note_site(unheld_record_edit_sites());
}

UnscopedWrites& row_read_sites() {
	static UnscopedWrites reads;
	return reads;
}

void note_row_read() {
	note_site(row_read_sites());
}

UnscopedWrites& clip_field_read_sites() {
	static UnscopedWrites reads;
	return reads;
}

void note_clip_field_read() {
	note_site(clip_field_read_sites());
}

UnscopedWrites& settings_read_sites() {
	static UnscopedWrites reads;
	return reads;
}

void note_settings_read() {
	note_site(settings_read_sites());
}

/// Prints each of @p writes' sites, one line each, under @p tag.
void print_sites(const UnscopedWrites& writes, const char* tag) {
	for (const auto& site : writes.sites) {
		char** names = backtrace_symbols(site.data(), static_cast<int>(site.size()));
		std::string line = tag;
		for (std::size_t i = 0; names != nullptr && i < site.size() && site[i] != nullptr; ++i) {
			line += " | ";
			line += names[i];
		}
		std::free(static_cast<void*>(names));
		std::printf("%s\n", line.c_str());
	}
}

} // namespace

DELUGE_SCENARIO_DECLARE(scenes_spec);

/// Called right after deluge_app_init() (scenario_table.h's `onAppInit`).
extern "C" void deluge_scenario_scenes_spec_on_app_init(void);

namespace {
/// The file's exit code: 0 when every example passed; -1 before it has run.
int g_exit = -1;
} // namespace

extern "C" {

void deluge_scenario_scenes_spec_on_app_init(void) {
	const char* id = std::getenv("SCENES_SPEC");
	if (id == nullptr || id[0] == '\0') {
		std::printf("SCENES-SPEC no file: set SCENES_SPEC\n");
		g_exit = 2;
		return;
	}
	if (std::strcmp(id, "--list") == 0) {
		for (size_t i = 0; i < deluge_scenes_spec_count(); i++) {
			std::printf("SCENES-SPEC-ID %s\n", deluge_scenes_spec_id(i));
		}
		std::fflush(stdout);
		std::_Exit(0);
	}
	const DelugeSceneSpecEntry* entry = deluge_scenes_spec_find(id);
	if (entry == nullptr) {
		std::printf("SCENES-SPEC unknown %s\n", id);
		g_exit = 2;
		return;
	}
	// The specs were written against an app with no UI open: each one installs what it drives. deluge_app_init has
	// already opened the root UI, so it goes first.
	deluge::app::take_down_uis();
	// Nor did they run under a live audio tier: a render between an example's write and its check would consume state
	// it set (an arpeggiator's restart flag, a voice). Held for the whole file, as `QuietAudio` holds it per example.
	std::optional<AudioEngine::AudioTickHold> audio_hold;
	audio_hold.emplace();
	const uint32_t render_note_row_faults = deluge_render_note_row_faults();
	// The render reads a row only as its clip published it (model/note/row_publication.h)
	const uint32_t render_row_reads = deluge::render_row_read_faults();
	const uint32_t render_row_list_reads = deluge::render_row_list_read_faults();
	const uint32_t row_play_unheld = deluge::players::rowPlayWritesUnheld();
	const uint32_t row_reads_unheld = deluge::players::rowPlayReadsUnheld();
	const uint32_t row_room_misses = deluge::players::rowPlayerRoomMisses;
	const uint32_t unobserved_rows = deluge::players::unobservedRowReads;
	const deluge::RenderReads render_reads = deluge::render_reads();
	row_read_sites().sites.clear();
	deluge::set_row_read_hook(note_row_read);
	// Nor the song's settings: only as the song published them (model/song/settings_publication.h)
	// Nor a clip's fields or audio record: it reads the clip's view (model/clip/clip_view.h)
	const uint32_t render_clip_field_reads = deluge::render_clip_field_read_faults();
	clip_field_read_sites().sites.clear();
	deluge::set_clip_field_read_hook(note_clip_field_read);
	const uint32_t render_settings_reads = deluge::render_settings_read_faults();
	settings_read_sites().sites.clear();
	// Nor a track's or kit row's plays before anything set them (model/topology/track_plays.h)
	const uint32_t plays_unseeded = deluge::render_plays_unseeded();
	deluge::set_settings_read_hook(note_settings_read);
	std::printf("SCENES-SPEC %s start\n", id);
	std::fflush(stdout);
	char program[] = "scenes_spec";
	char verbose[] = "--verbose";
	char* argv[] = {program, verbose, nullptr};
	// Every typed write the file's examples make is checked against the decode of its slot with the change in it.
	deluge::bridge::typedWriteAudit() = {.enabled = true};
	deluge::ui::shell::ownership_audit() = {};
	// Every lane write the file's examples make goes through one recorded path (project/lane_write_scope.h)
	deluge::project::reset_unscoped_lane_writes();
	unscoped_writes().sites.clear();
	deluge::project::set_unscoped_write_hook(note_unscoped_write);
	// And every owner-record write (project/record_store.h)
	deluge::project::reset_unscoped_record_writes();
	unscoped_record_write_sites().sites.clear();
	deluge::project::set_unscoped_record_write_hook(note_unscoped_record_write);
	// And every edit of a captured record is held by a step (or folded into the newest)
	deluge::project::reset_unheld_record_edits();
	unheld_record_edit_sites().sites.clear();
	deluge::project::set_unheld_record_edit_hook(note_unheld_record_edit);
	try {
		g_exit = entry->run(2, argv);
	} catch (const std::exception& e) {
		// An exception out of a spec is a failure of that file, whatever it was.
		std::printf("SCENES-SPEC %s threw: %s\n", id, e.what());
		g_exit = 99;
	} catch (...) {
		std::printf("SCENES-SPEC %s threw a non-standard exception\n", id);
		g_exit = 99;
	}
	audio_hold.reset();
	const deluge::bridge::TypedWriteAudit& audit = deluge::bridge::typedWriteAudit();
	std::printf("SLOT-WRITE-AUDIT %s writes=%u mismatches=%u %s\n", id, static_cast<unsigned>(audit.writes),
	            static_cast<unsigned>(audit.mismatches), audit.first.c_str());
	if (audit.mismatches != 0 && g_exit == 0) {
		g_exit = 1;
	}
	deluge::bridge::typedWriteAudit() = {}; // off for whatever the process runs next
	// Every shell the file built answered `Scene::owns` the way its renders then claimed.
	const deluge::ui::shell::OwnershipAudit ownership = deluge::ui::shell::ownership_audit();
	std::printf("INPUT-OWNERSHIP-AUDIT %s undeclared_claims=%u unclaimed_owned=%u\n", id,
	            static_cast<unsigned>(ownership.undeclared_claims), static_cast<unsigned>(ownership.unclaimed_owned));
	if ((ownership.undeclared_claims != 0 || ownership.unclaimed_owned != 0) && g_exit == 0) {
		g_exit = 1;
	}
	deluge::ui::shell::ownership_audit() = {};
	deluge::project::set_unscoped_write_hook(nullptr);
	const uint32_t unscoped = deluge::project::unscoped_lane_writes();
	std::printf("LANE-WRITE-AUDIT %s unscoped=%u\n", id, static_cast<unsigned>(unscoped));
	// Every lane write says how the history holds it (LaneWriteScope): one in no scope fails the file, its callers
	// below
	if (unscoped != 0 && g_exit == 0) {
		g_exit = 1;
	}
	print_sites(unscoped_writes(), "LANE-WRITE-SITE");
	deluge::project::set_unscoped_record_write_hook(nullptr);
	const uint32_t unscoped_records = deluge::project::unscoped_record_writes();
	std::printf("RECORD-WRITE-AUDIT %s unscoped=%u\n", id, static_cast<unsigned>(unscoped_records));
	// Every owner-record write says how the history holds it, as a lane write does
	if (unscoped_records != 0 && g_exit == 0) {
		g_exit = 1;
	}
	print_sites(unscoped_record_write_sites(), "RECORD-WRITE-SITE");
	deluge::project::set_unheld_record_edit_hook(nullptr);
	const uint32_t unheld = deluge::project::unheld_record_edits();
	std::printf("RECORD-EDIT-AUDIT %s unheld=%u\n", id, static_cast<unsigned>(unheld));
	// An edit no step holds strands the steps that hold its record: each is a step, or folds into the newest
	if (unheld != 0 && g_exit == 0) {
		g_exit = 1;
	}
	print_sites(unheld_record_edit_sites(), "RECORD-EDIT-SITE");
	// The clip lists respaced: each a place write behind the records, which older steps holding a moved place refuse
	std::printf("CLIP-RANKS-AUDIT %s respaced=%u\n", id, static_cast<unsigned>(deluge::project::clip_ranks_respaced()));
	// The render writes no note row: a take's notes are the drain's (model/channel/recording_changes.h)
	const uint32_t note_rows = deluge_render_note_row_faults() - render_note_row_faults;
	std::printf("RENDER-WRITE-AUDIT %s note_rows=%u\n", id, static_cast<unsigned>(note_rows));
	if (note_rows != 0 && g_exit == 0) {
		g_exit = 1;
	}
	deluge::set_row_read_hook(nullptr);
	const uint32_t row_reads = deluge::render_row_read_faults() - render_row_reads;
	std::printf("RENDER-ROW-READ %s n=%u\n", id, static_cast<unsigned>(row_reads));
	print_sites(row_read_sites(), "RENDER-ROW-READ-SITE");
	if (row_reads != 0 && g_exit == 0) {
		g_exit = 1;
	}
	// The render's reads of clip fields, clip lists and outputs over the file (util/render_model_writes.h): reported,
	// not judged, until the waves that move them gate them at zero
	const deluge::RenderReads reads_after = deluge::render_reads();
	std::printf("RENDER-READS %s clip_fields=%u clip_lists=%u outputs=%u\n", id,
	            static_cast<unsigned>(reads_after.clip_fields - render_reads.clip_fields),
	            static_cast<unsigned>(reads_after.clip_lists - render_reads.clip_lists),
	            static_cast<unsigned>(reads_after.outputs - render_reads.outputs));
	deluge::set_clip_field_read_hook(nullptr);
	const uint32_t clip_field_reads = deluge::render_clip_field_read_faults() - render_clip_field_reads;
	std::printf("RENDER-CLIP-FIELD-FAULT %s n=%u\n", id, static_cast<unsigned>(clip_field_reads));
	print_sites(clip_field_read_sites(), "RENDER-CLIP-FIELD-FAULT-SITE");
	if (clip_field_reads != 0 && g_exit == 0) {
		g_exit = 1;
	}
	deluge::set_settings_read_hook(nullptr);
	const uint32_t settings_reads = deluge::render_settings_read_faults() - render_settings_reads;
	std::printf("RENDER-SETTINGS-READ %s n=%u\n", id, static_cast<unsigned>(settings_reads));
	print_sites(settings_read_sites(), "RENDER-SETTINGS-READ-SITE");
	if (settings_reads != 0 && g_exit == 0) {
		g_exit = 1;
	}
	// Nor does it walk a clip's row list, but a kit's or a take's (players::render_walks_rows())
	const uint32_t row_lists = deluge::render_row_list_read_faults() - render_row_list_reads;
	std::printf("RENDER-ROW-LIST-READ %s n=%u\n", id, static_cast<unsigned>(row_lists));
	if (row_lists != 0 && g_exit == 0) {
		g_exit = 1;
	}
	// A row's play state is the render's: written off it only with the render held (processing/players/row_player.h)
	const uint32_t play_unheld = deluge::players::rowPlayWritesUnheld() - row_play_unheld;
	const uint32_t reads_unheld = deluge::players::rowPlayReadsUnheld() - row_reads_unheld;
	std::printf("ROW-PLAY-AUDIT %s unheld=%u reads_unheld=%u room_misses=%u unobserved=%u\n", id,
	            static_cast<unsigned>(play_unheld), static_cast<unsigned>(reads_unheld),
	            static_cast<unsigned>(deluge::players::rowPlayerRoomMisses - row_room_misses),
	            static_cast<unsigned>(deluge::players::unobservedRowReads - unobserved_rows));
	if ((play_unheld != 0 || reads_unheld != 0) && g_exit == 0) {
		g_exit = 1;
	}
	// The render plays each clip's rows as published: settled, every clip's table matches its records
	// (model/note/row_publication.h)
	if (currentSong != nullptr) {
		currentSong->live.rows.settle(*currentSong);
		const int32_t stale = currentSong->live.rows.check(*currentSong);
		const uint32_t passes = currentSong->live.rows.stale_seen();
		const uint32_t retired = currentSong->live.rows.retired_while_played();
		std::printf("ROW-PUBLISH-AUDIT %s stale=%d passes_stale=%u retired_played=%u\n", id, static_cast<int>(stale),
		            static_cast<unsigned>(passes), static_cast<unsigned>(retired));
		if ((stale != 0 || passes != 0 || retired != 0) && g_exit == 0) {
			g_exit = 1;
		}
		// The render reads each clip's view as published: settled, every clip's view matches its records
		const int32_t views = currentSong->live.rows.check_views(*currentSong);
		const uint32_t view_passes = currentSong->live.rows.views_stale_seen();
		std::printf("VIEW-PUBLISH-AUDIT %s stale=%d passes_stale=%u\n", id, static_cast<int>(views),
		            static_cast<unsigned>(view_passes));
		if ((views != 0 || view_passes != 0) && g_exit == 0) {
			g_exit = 1;
		}
	}
	// A batch's topology snapshot and track table are taken with it, never left behind (model/note/row_publication.h)
	const uint32_t declined = deluge::model::batch_parts_declined();
	std::printf("BATCH-TAKE %s declined=%u render_operation_ends=%u\n", id, static_cast<unsigned>(declined),
	            static_cast<unsigned>(deluge::model::render_operation_ends()));
	if (declined != 0 && g_exit == 0) {
		g_exit = 1;
	}
	// What the render plays from each track and kit row, built from the records, against the engine
	// (model/topology/track_plays.h): a value the records would play otherwise fails the scene
	if (deluge_plays_record_audit(id) != 0 && g_exit == 0) {
		g_exit = 1;
	}
	const uint32_t unseeded = deluge::render_plays_unseeded() - plays_unseeded;
	std::printf("RENDER-PLAYS-UNSEEDED %s unseeded=%u\n", id, static_cast<unsigned>(unseeded));
	if (unseeded != 0 && g_exit == 0) {
		g_exit = 1;
	}
	// Each hold of the render the file made, under its site: the inventory later plans burn down (informational)
	static const char* hold_id;
	hold_id = id;
	deluge::playback::MaskedSpan::forEachSite([](const deluge::playback::MaskedSpan::Site& site) {
		if (site.file != nullptr) {
			std::printf("HOLD-SITE %s site=%s at=%s:%u count=%u longest_us=%u\n", hold_id, site.name, site.file,
			            static_cast<unsigned>(site.line), static_cast<unsigned>(site.count),
			            static_cast<unsigned>(site.longestUs));
		}
		else {
			std::printf("HOLD-SITE %s site=%s at=- count=%u longest_us=%u\n", hold_id, site.name,
			            static_cast<unsigned>(site.count), static_cast<unsigned>(site.longestUs));
		}
	});
	std::printf("HOLD-SITE-DROPPED %s n=%u\n", id, static_cast<unsigned>(deluge::playback::MaskedSpan::droppedSites()));
	std::printf("SCENES-SPEC %s exit=%d\n", id, g_exit);
	std::fflush(stdout);
}

void deluge_scenario_scenes_spec_begin(void) {
}

bool deluge_scenario_scenes_spec_complete(void) {
	std::printf("SCENES-SPEC-RESULT failures=%d\n", g_exit == 0 ? 0 : 1);
	std::fflush(stdout);
	return true;
}

void deluge_scenario_scenes_spec_dispatch_step(void) {
}

bool deluge_scenario_scenes_spec_step_done(void) {
	return true;
}

int32_t deluge_scenario_scenes_spec_failures(void) {
	return g_exit == 0 ? 0 : 1;
}

} // extern "C"
