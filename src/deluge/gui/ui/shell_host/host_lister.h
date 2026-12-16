#pragma once

/// @file
/// @brief The host's `bind::Lister`: one folder listed through the directory channel, walked whole from its snapshot,
///        merged with the song's instruments, sorted and de-duplicated as main's browser lists.

#include "definitions_cxx.hpp"
#include "storage/browse/timed_lister.h"
#include "storage/directory_open.h"
#include "ui/scenes/bind/ports/lister.h"

#include <cstdint>
#include <optional>
#include <string>

namespace deluge::gui::shell_host {

/// @brief Lists one folder at a time through the directory channel.
///
/// Three kinds of instance list: the browsers' (`lister()`), while a browser is up; `InstrumentLoad`'s, for the preset
/// walks a view starts; and the engine host's, for the MIDI next song. The channel holds one request, keyed by its
/// path: a lister whose request another displaced asks again when it next polls, so two listers listing at once cost
/// each other re-requests, never a wrong folder. A walk runs only when no browser is up, so the two should never meet;
/// a walk's request made while the browsers' lister has a job out is counted (`collisions`) and, in alpha and beta
/// builds, refused with `Error::BUG`. The browsers' lister is never refused: a browser that opens over a walk still
/// out lists, and the walk's open asks again. A yielding lister (the next song's, which can arrive at any time) never
/// contends: it waits while any other lister has a job out, and lets its own open go when one starts (`yields`).
class HostLister final : public deluge::storage::TimedLister {
public:
	/// @brief Who lists through an instance.
	enum class Role : uint8_t {
		Browsers, ///< the browsers' lister: never refused
		Walk,     ///< a preset walk's: refused while the browsers' lister has a job out
		Yielding, ///< gives the channel to every other lister: waits while one has a job out, lets its own go when
		          ///< one starts
	};

	explicit HostLister(Role role = Role::Walk) : role_{role} {}
	HostLister(const HostLister&) = delete;
	HostLister& operator=(const HostLister&) = delete;
	~HostLister() override;

	void request(const deluge::ui::scenes::bind::ListingSpec& spec) override;
	[[nodiscard]] deluge::ui::scenes::bind::ListerPoll poll() override;
	[[nodiscard]] deluge::ui::scenes::bind::FolderListing take() override;
	[[nodiscard]] deluge::ui::scenes::bind::ListingOutcome outcome() const override { return outcome_; }
	void drop() override;

	/// @return When the open out gives up on the card, on the app loop's clock; `runtime::kNever` with no job out.
	[[nodiscard]] uint64_t waitDeadlineUs() const override;
	/// @return Walk requests made while the browsers' lister had a job out.
	[[nodiscard]] static int32_t collisions();
	/// @return Times a yielding lister held or let go its job because another lister had a job out.
	[[nodiscard]] static int32_t yields();

private:
	/// Where a job is: which open it makes next.
	enum class Stage : uint8_t {
		Asked,   ///< the folder asked for
		Default, ///< the default folder, the asked-for one missing
		Create,  ///< the default folder, made as it opens
	};
	/// One listing in progress.
	struct Job {
		deluge::ui::scenes::bind::ListingSpec spec;
		Stage stage = Stage::Asked;
		std::string dir; ///< the folder the next open opens
		storage::DirectoryOpen open{storage::kDirectoryStallUs};
	};

	/// @brief Start @p job, noting the browsers' job out.
	void startJob(Job job);
	/// @brief End the job out, if one is.
	void endJob();
	/// @brief The job ends in failure with @p error.
	deluge::ui::scenes::bind::ListerPoll fail(Error error);
	/// @brief Walk @p folder's snapshot into a listing of the job's folder, and finish it.
	deluge::ui::scenes::bind::ListerPoll land(deluge::io::Directory& folder);

	Role role_;
	std::optional<Job> job_;
	std::optional<deluge::ui::scenes::bind::FolderListing> landed_;
	deluge::ui::scenes::bind::ListingOutcome outcome_;
	/// A request that failed before any open: answered by the next poll.
	std::optional<Error> refused_;
	/// A yielding job held while another lister lists: its open let go, asked again once the channel is free.
	bool held_{false};
};

} // namespace deluge::gui::shell_host
