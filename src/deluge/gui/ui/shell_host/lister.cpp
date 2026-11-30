/// @file
/// @brief The host's `bind::Lister`: one folder listed through the directory channel, walked whole from its snapshot,
///        merged with the song's instruments, sorted and de-duplicated as the legacy catalogue lists.
///
/// A listing is a job of up to three opens: the folder asked for; when it is missing the default folder; when that is
/// missing too the default folder made and opened. A poll goes on through every open answered at once and stops at one
/// the channel has not answered, so a resumed job never redoes an open it made. Only the open waits on the card: the
/// walk reads the channel's in-memory snapshot, and the merge, sort and de-duplication touch no card at all.

#include "gui/ui/shell_host/listing_kinds.h"
#include "gui/ui/shell_host/shell_host.h"

#include "definitions_cxx.hpp"
#include "io/file.hpp"
#include "model/instrument/instrument.h"
#include "model/output.h"
#include "model/song/song.h"
#include "storage/directory_open.h"
#include "storage/file_catalogue.h"
#include "ui/scenes/bind/ports/lister.h"
#include "util/name_compare.h"
#include "util/string.h"

#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <utility>

namespace deluge::gui::shell_host {
namespace {

using deluge::ui::scenes::bind::FolderListing;
using deluge::ui::scenes::bind::ListerPoll;
using deluge::ui::scenes::bind::ListingOutcome;
using deluge::ui::scenes::bind::ListingSpec;
using deluge::ui::scenes::bind::ListingStep;

/// The names' order: legacy's `strcmpspecial`, octaves from C, note names as the listing asks.
int name_order(const char* a, const char* b, bool note_names) {
	shouldInterpretNoteNames = note_names;
	octaveStartsFromA = false;
	return strcmpspecial(a, b);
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
	for (const bool hibernating : {false, true}) {
		Output* output =
		    hibernating ? currentSong->live.media.first_hibernating_instrument : currentSong->live.media.first_output;
		for (; output != nullptr; output = output->next) {
			if (output->type != *type) {
				continue;
			}
			auto* const instrument = static_cast<Instrument*>(output);
			if (instrument->dirPath != dir) {
				continue;
			}
			if (!listing.add(instrument->name + ".XML", false, /*in_song=*/true, instrument->mightExistOnCard,
			                 reinterpret_cast<uintptr_t>(instrument))) {
				return false;
			}
		}
	}
	return true;
}

class HostLister final : public deluge::ui::scenes::bind::Lister {
public:
	void request(const ListingSpec& spec) override;
	[[nodiscard]] ListerPoll poll() override;
	[[nodiscard]] FolderListing take() override {
		FolderListing out = landed_.has_value() ? std::move(*landed_) : FolderListing{};
		landed_.reset();
		return out;
	}
	[[nodiscard]] ListingOutcome outcome() const override { return outcome_; }
	void drop() override {
		job_.reset();
		landed_.reset();
	}

private:
	/// Where a job is: which open it makes next.
	enum class Stage : uint8_t {
		Asked,   ///< the folder asked for
		Default, ///< the default folder, the asked-for one missing
		Create,  ///< the default folder, made as it opens
	};
	/// One listing in progress.
	struct Job {
		ListingSpec spec;
		Stage stage = Stage::Asked;
		std::string dir; ///< the folder the next open opens
		storage::DirectoryOpen open{storage::kDirectoryStallUs};
	};

	/// @brief The job ends in failure with @p error.
	ListerPoll fail(Error error) {
		job_.reset();
		outcome_.error = static_cast<int16_t>(error);
		return ListerPoll::Failed;
	}
	/// @brief Walk @p folder's snapshot into a listing of @p job's folder, and finish it.
	ListerPoll land(Job& job, deluge::io::Directory& folder);

	std::optional<Job> job_;
	std::optional<FolderListing> landed_;
	ListingOutcome outcome_;
	/// A request that failed before any open: answered by the next poll.
	std::optional<Error> refused_;
};

void HostLister::request(const ListingSpec& spec) {
	job_.reset();
	landed_.reset();
	refused_.reset();
	outcome_ = {};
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
	job_.emplace(Job{.spec = spec, .dir = std::move(dir)});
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
	Job& job = *job_;
	// One open per stage. A stage whose open is answered at once (before boot, where the open is direct) moves straight
	// on to the next in this poll, as legacy's listing fell back within one read; one the channel has not answered
	// waits for the next poll.
	while (true) {
		const bool create = job.stage == Stage::Create;
		if (create && !storage::usingDirectoryChannel()) {
			// Before boot the open is direct and makes nothing itself: the folder is made here, where blocking is
			// legal.
			(void)storage::FileCatalogue::makeFolder(job.dir);
		}
		auto opened = job.open.poll(job.dir.c_str(), create);
		if (opened.has_value()) {
			return land(job, *opened);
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
		job.stage = deluge::string::caselessEquals(job.dir, fallback) ? Stage::Create : Stage::Default;
		job.dir = fallback;
		job.spec.start_at.clear();
		job.open.reset();
	}
}

ListerPoll HostLister::land(Job& job, deluge::io::Directory& folder) {
	const ListingSpec& spec = job.spec;
	FolderListing listing{job.dir, &name_order, spec.interpret_note_names};
	char const** const extensions = extensions_of(spec.kinds);
	if (spec.observer != nullptr) {
		spec.observer->restart();
	}
	while (true) {
		auto read = folder.read();
		if (!read.has_value() || !read->has_value()) {
			break; // the end, or an entry the snapshot cannot give: what was read is listed, as legacy lists it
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
	job_.reset();
	landed_ = std::move(listing);
	return ListerPoll::Landed;
}

} // namespace

deluge::ui::scenes::bind::Lister& lister() {
	// Never destroyed: a scene's browse, itself a static, may drop its listing from a destructor that runs after this
	// function's statics are gone.
	alignas(HostLister) static std::byte storage[sizeof(HostLister)];
	static HostLister* const host = new (storage) HostLister;
	return *host;
}

Instrument* instrument_of(uint64_t id) {
	return reinterpret_cast<Instrument*>(static_cast<uintptr_t>(id));
}

} // namespace deluge::gui::shell_host
