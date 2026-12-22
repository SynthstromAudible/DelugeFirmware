/// @file
/// @brief The host's `bind::Lister`: one folder listed through the directory channel, walked whole from its snapshot,
///        merged with the song's instruments, sorted and de-duplicated as main's browser lists.
///
/// A listing is a job of up to three opens: the folder asked for; when it is missing the default folder; when that is
/// missing too the default folder made and opened. A poll goes on through every open answered at once and stops at one
/// the channel has not answered, so a resumed job never redoes an open it made. Only the open waits on the card: the
/// walk reads the channel's in-memory snapshot, and the merge, sort and de-duplication touch no card at all.

#include "gui/ui/shell_host/lister.h"
#include "base/error.h"
#include "definitions.h"
#include "gui/ui/shell_host/host_lister.h"
#include "gui/ui/shell_host/listing_kinds.h"
#include "storage/browse/walks/listing_ids.h"

#include "definitions_cxx.hpp"
#include "io/file.hpp"
#include "libdeluge/file_io.h"
#include "model/instrument/instrument.h"
#include "model/output.h"
#include "model/song/output_pool.h"
#include "model/song/song.h"
#include "runtime/app_loop.h"
#include "storage/directory_open.h"
#include "storage/make_folder.h"
#include "storage/storage_manager.h"
#include "ui/scenes/bind/ports/lister.h"

#include <strings.h>

import std.compat;
import deluge.base.text.ascii;
import deluge.storage.files.name_order;

namespace deluge::gui::shell_host {
namespace {

using deluge::ui::scenes::bind::FolderListing;
using deluge::ui::scenes::bind::ListerPoll;
using deluge::ui::scenes::bind::ListingOutcome;
using deluge::ui::scenes::bind::ListingSpec;
using deluge::ui::scenes::bind::ListingStep;

/// The names' order: the browser's, note names as the listing asks.
int name_order(const char* a, const char* b, bool note_names) {
	const std::weak_ordering o = deluge::storage::files::compare_names(a, b, {.note_names = note_names});
	return o < 0 ? -1 : (o > 0 ? 1 : 0);
}

/// @return Whether @p name has one of @p extensions (NULL-terminated), ignoring case.
[[nodiscard]] bool has_extension(const char* name, char const** extensions) {
	const char* const dot = std::strrchr(name, '.');
	if (dot == nullptr) {
		return false;
	}
	for (char const** e = extensions; *e != nullptr; ++e) {
		if (strcasecmp(dot + 1, *e) == 0) {
			return true;
		}
	}
	return false;
}

/// @brief Add the song's instruments of @p spec's type whose folder is @p dir, live then hibernating: a song
///        instrument's name is taken whether or not it is on the card.
/// @return False when there was no memory for one.
[[nodiscard]] bool add_song_instruments(const ListingSpec& spec, const std::string& dir, FolderListing& listing) {
	const std::optional<OutputType> type = output_type_of(spec.song_instruments);
	if (!type.has_value() || currentSong == nullptr) {
		return true;
	}
	// A hibernating instrument is out of the song, as main's `FileItem::setupWithInstrument` lists it; one an undo step
	// holds is not listed at all, but for the one the spec wakes (a preset run's first device, edited, on the run's
	// track)
	const auto add = [&](Output* output, bool in_song) {
		if (output->type != *type) {
			return true;
		}
		auto* const instrument = static_cast<Instrument*>(output);
		return instrument->dirPath != dir
		       || listing.add(instrument->name + ".XML", false, in_song, instrument->mightExistOnCard,
		                      storage::browse::listing_id_of(instrument));
	};
	for (Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
		if (!add(output, true)) {
			return false;
		}
	}
	const model::OutputPool& pool = currentSong->live.parked;
	for (Output* output : pool.parked()) {
		// Woken only as main would have kept it: an edited synth or kit (main deleted an unedited one it replaced)
		const bool woken = spec.wake_track != 0 && output->id() == spec.wake_track
		                   && output->type != OutputType::MIDI_OUT
		                   && static_cast<const Instrument*>(output)->editedByUser;
		if ((woken || !pool.held(*output)) && !add(output, false)) {
			return false;
		}
	}
	return true;
}

/// Whether the browsers' lister has a job out: a walk's request then collides with it.
bool g_browsers_listing = false;
/// Walk requests that collided with it.
int32_t g_collisions = 0;
/// Walk listers with a job out (`InstrumentLoad`'s, and a scenario's own): a yielding lister waits while any has.
int32_t g_walk_jobs = 0;
/// Times a yielding lister held or let go its job for another's.
int32_t g_yields = 0;

/// @return Whether a lister that a yielding one gives way to has a job out.
[[nodiscard]] bool others_listing() {
	return g_browsers_listing || g_walk_jobs > 0;
}

} // namespace

HostLister::~HostLister() {
	endJob();
}

void HostLister::startJob(Job job) {
	job_.emplace(std::move(job));
	if (role_ == Role::Browsers) {
		g_browsers_listing = true;
	}
	else if (role_ == Role::Walk) {
		++g_walk_jobs;
	}
}

void HostLister::endJob() {
	if (job_.has_value()) {
		if (role_ == Role::Browsers) {
			g_browsers_listing = false;
		}
		else if (role_ == Role::Walk) {
			--g_walk_jobs;
		}
	}
	job_.reset();
	held_ = false;
}

ListerPoll HostLister::fail(Error error) {
	endJob();
	outcome_.error = static_cast<int16_t>(error);
	return ListerPoll::Failed;
}

FolderListing HostLister::take() {
	FolderListing out = landed_.has_value() ? std::move(*landed_) : FolderListing{};
	landed_.reset();
	return out;
}

void HostLister::drop() {
	endJob();
	landed_.reset();
}

uint64_t HostLister::waitDeadlineUs() const {
	return job_.has_value() ? job_->open.deadlineUs() : deluge::runtime::kNever;
}

int32_t HostLister::collisions() {
	return g_collisions;
}

int32_t HostLister::yields() {
	return g_yields;
}

void HostLister::request(const ListingSpec& spec) {
	endJob();
	landed_.reset();
	refused_.reset();
	outcome_ = {};
	if (role_ == Role::Walk && g_browsers_listing) {
		// Counted in every build. Refused where errors are surfaced; a release build lists anyway, the displaced open
		// asking again.
		++g_collisions;
		if (ALPHA_OR_BETA_VERSION) {
			refused_ = Error::BUG;
			return;
		}
	}
	std::string dir;
	switch (spec.step) {
	case ListingStep::OPEN:
		dir = spec.path.empty() ? spec.base_dir : spec.path;
		break;
	case ListingStep::INTO_FOLDER:
		if (spec.path.empty()) {
			refused_ = Error::BUG;
			return;
		}
		dir = spec.base_dir.empty() ? spec.path : spec.base_dir + "/" + spec.path;
		break;
	case ListingStep::UP_LEVEL: {
		const std::size_t slash = spec.base_dir.rfind('/');
		if (slash == std::string::npos || slash == 0) {
			refused_ = Error::NO_FURTHER_DIRECTORY_LEVELS_TO_GO_UP;
			return;
		}
		outcome_.entered_text = spec.base_dir.substr(slash + 1);
		dir = spec.base_dir.substr(0, slash);
		break;
	}
	case ListingStep::BY_PATH: {
		const std::size_t slash = spec.path.rfind('/');
		outcome_.entered_text = slash == std::string::npos ? spec.path : spec.path.substr(slash + 1);
		dir = slash == std::string::npos ? std::string{} : spec.path.substr(0, slash);
		break;
	}
	case ListingStep::RELOAD:
		dir = spec.base_dir;
		break;
	}
	startJob(Job{.spec = spec, .dir = std::move(dir)});
}

ListerPoll HostLister::poll() {
	if (refused_.has_value()) {
		const Error error = *refused_;
		refused_.reset();
		return fail(error);
	}
	if (!job_.has_value()) {
		return landed_.has_value() ? ListerPoll::Landed : ListerPoll::Idle;
	}
	if (role_ == Role::Yielding) {
		if (others_listing()) {
			if (!held_) {
				// Let the open go: the channel answers the other lister's path, and this one's wait starts again from
				// nothing once it asks, so it never runs out its stall bound on another's account.
				job_->open.reset();
				held_ = true;
				++g_yields;
			}
			return ListerPoll::Waiting;
		}
		held_ = false;
	}
	Job& job = *job_;
	// One open per stage. A stage whose open is answered at once (before boot, where the open is direct) moves straight
	// on to the next in this poll, as main's listing falls back within one read; one the channel has not answered
	// waits for the next poll.
	while (true) {
		const bool create = job.stage == Stage::Create;
		if (create && !storage::usingDirectoryChannel()) {
			// Before boot the open is direct and makes nothing itself: the folder is made here, where blocking is
			// legal.
			(void)storage::makeFolders(job.dir);
		}
		auto opened = job.open.poll(job.dir.c_str(), create);
		if (opened.has_value()) {
			return land(*opened);
		}
		const Error error = opened.error();
		if (error == Error::LISTING_DEFERRED) {
			return ListerPoll::Waiting;
		}
		const std::string& fallback = job.spec.default_dir;
		if (error != Error::FOLDER_DOESNT_EXIST || job.spec.step == ListingStep::BY_PATH || fallback.empty()
		    || job.stage == Stage::Create) {
			// BY_PATH names a file: a missing folder means the file is not there either.
			return fail(job.spec.step == ListingStep::BY_PATH && error == Error::FOLDER_DOESNT_EXIST
			                ? Error::FILE_NOT_FOUND
							: error);
		}
		// The asked-for folder is missing: the default folder, and when that is missing too, the default folder made.
		job.stage = base::text::caseless_equal(job.dir, fallback) ? Stage::Create : Stage::Default;
		job.dir = fallback;
		job.spec.start_at.clear();
		job.open.reset();
	}
}

ListerPoll HostLister::land(deluge::io::Directory& folder) {
	// The mount edge, collected wherever a folder opens: the channel's driver mounts the card on the storage tier and
	// tells no one, so this is what runs `firstCardRead()` after a mount it made.
	StorageManager::noticeCardMount();
	const Job& job = *job_;
	const ListingSpec& spec = job.spec;
	FolderListing listing{job.dir, &name_order, spec.interpret_note_names};
	char const** const extensions = extensions_of(spec.kinds);
	if (spec.observer != nullptr) {
		spec.observer->restart();
	}
	while (true) {
		auto read = folder.read();
		if (!read.has_value() || !read->has_value()) {
			break; // the end, or an entry the snapshot cannot give: what was read is listed, as main lists it
		}
		const DelugeDirEntry& entry = **read;
		if (entry.name[0] == '.') {
			continue;
		}
		if (entry.is_directory ? !spec.allow_folders : !has_extension(entry.name, extensions)) {
			continue;
		}
		if (!entry.is_directory && spec.observer != nullptr) {
			spec.observer->observe(entry.name);
		}
		if (!listing.add(entry.name, entry.is_directory)) {
			return fail(Error::INSUFFICIENT_RAM);
		}
	}

	if (!add_song_instruments(spec, job.dir, listing)) {
		return fail(Error::INSUFFICIENT_RAM);
	}

	listing.sort();
	if (!spec.allow_folders_sharing_name_with_file) {
		listing.drop_shadowed();
	}
	if (spec.step == ListingStep::BY_PATH && !listing.search(outcome_.entered_text).exact) {
		return fail(Error::FILE_NOT_FOUND);
	}
	endJob();
	landed_ = std::move(listing);
	return ListerPoll::Landed;
}

deluge::ui::scenes::bind::Lister& lister() {
	// Never destroyed: a scene's browse, itself a static, may drop its listing from a destructor that runs after this
	// function's statics are gone.
	alignas(HostLister) static std::byte storage[sizeof(HostLister)];
	static HostLister* const host = new (storage) HostLister{HostLister::Role::Browsers};
	return *host;
}

} // namespace deluge::gui::shell_host
