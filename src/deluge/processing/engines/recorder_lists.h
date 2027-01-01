/*
 * Copyright © 2027 Synthstrom Audible Limited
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
#pragma once

/// @file
/// @brief RecorderLists: the recorders alive, which the interaction tier owns, and the recorders the render feeds,
///        which the render owns, with the requests that carry a recorder from one to the other.

import std.compat;
import deluge.base.concurrency.spsc_ring;

namespace AudioEngine {

/// @brief A recorder's places in RecorderLists. Each field has one tier that writes it.
template <class R>
struct RecorderLinks {
	R* feedNext = nullptr;   ///< [audio] The next recorder the render feeds.
	R* rosterNext = nullptr; ///< [interaction] The next recorder alive.
	/// [audio] The render has attached the recorder: it has worked out its start and may feed it.
	bool attached = false;
	/// [interaction] The recorder's detach has been asked for.
	bool detachAsked = false;
	/// [audio] writes, [interaction] reads: the render has let go of the recorder and will not reach it again.
	std::atomic<bool> detached{false};
};

/// @brief The recorders alive and the recorders the render feeds, each list with one writer.
///
/// The interaction tier builds and frees recorders, and walks the roster: every recorder alive. The render walks the
/// feed list, and only the render changes it, at the top of a block, from the requests the interaction tier queued:
/// an attach links a recorder in and works out where its take starts from the render's own cursor; a detach unlinks
/// it and says so, after which the interaction tier may free it. A recorder the render builds itself (a clip's take,
/// begun on the tick) it attaches at once, and hands to the interaction tier's roster through a queue of its own.
///
/// A tier that holds the render out (an AudioExcludedSection) may take the requests in its place: then it is the one
/// side consuming them, as the queue allows.
///
/// @tparam R the recorder: its `links` member is its RecorderLinks<R>.
template <class R>
class RecorderLists {
public:
	/// How many requests each way may wait for the other tier.
	static constexpr std::size_t kQueued = 16;

	RecorderLists() = default;
	RecorderLists(const RecorderLists&) = delete;
	RecorderLists& operator=(const RecorderLists&) = delete;

	/// @brief [interaction] Add @p recorder to the roster and ask the render to attach it.
	/// @return false, changing nothing, when the render has too many requests still to take.
	[[nodiscard]] bool add(R& recorder) {
		if (!toRender_.try_push(Request{.kind = Request::Kind::Attach, .recorder = &recorder})) {
			return false;
		}
		recorder.links.rosterNext = roster_;
		roster_ = &recorder;
		return true;
	}

	/// @brief [interaction] Ask the render to detach @p recorder, once. A detach that finds the queue full is asked
	///        again at the next call.
	/// @return Whether the detach has been asked for.
	bool ask_detach(R& recorder) {
		if (!recorder.links.detachAsked) {
			recorder.links.detachAsked =
			    toRender_.try_push(Request{.kind = Request::Kind::Detach, .recorder = &recorder});
		}
		return recorder.links.detachAsked;
	}

	/// @brief [interaction] Whether the render has let go of @p recorder: it may then be taken off the roster and
	/// freed.
	[[nodiscard]] static bool detached(const R& recorder) noexcept {
		return recorder.links.detached.load(std::memory_order_acquire);
	}

	/// @brief [interaction] Take a detached @p recorder off the roster.
	void forget(R& recorder) noexcept {
		for (R** link = &roster_; *link != nullptr; link = &(*link)->links.rosterNext) {
			if (*link == &recorder) {
				*link = recorder.links.rosterNext;
				recorder.links.rosterNext = nullptr;
				return;
			}
		}
	}

	/// @brief [interaction] The roster's first recorder, after those the render built have joined it. Walk on through
	///        `links.rosterNext`.
	[[nodiscard]] R* roster() {
		(void)fromRender_.drain(
		    [this](R* recorder) {
			    recorder->links.rosterNext = roster_;
			    roster_ = recorder;
		    },
		    kQueued);
		return roster_;
	}

	/// @brief [audio] Attach @p recorder, which the render built, at once, and hand it to the roster.
	/// @param start called with the recorder to work out its start, before the render can feed it
	/// @return false, changing nothing, when the roster has too many of the render's recorders still to take.
	template <std::invocable<R&> Start>
	[[nodiscard]] bool attach_now(R& recorder, Start start) {
		if (!fromRender_.try_push(&recorder)) {
			return false;
		}
		link(recorder, start);
		return true;
	}

	/// @brief [audio] Take the interaction tier's requests: attach and detach recorders. At a block's top, before the
	///        render feeds any recorder, or by a tier holding the render out.
	/// @param start called with each recorder attached, to work out its start, before the render can feed it
	template <std::invocable<R&> Start>
	void take(Start start) {
		(void)toRender_.drain(
		    [&](Request request) {
			    if (request.kind == Request::Kind::Attach) {
				    link(*request.recorder, start);
			    }
			    else {
				    unlink(*request.recorder);
			    }
		    },
		    kQueued);
	}

	/// @brief [audio] The first recorder the render feeds. Walk on through `links.feedNext`.
	[[nodiscard]] R* fed() const noexcept { return fed_; }

private:
	struct Request {
		enum class Kind : uint8_t { Attach, Detach };
		Kind kind = Kind::Attach;
		R* recorder = nullptr;
	};

	template <class Start>
	void link(R& recorder, Start& start) {
		start(recorder);
		recorder.links.attached = true;
		recorder.links.feedNext = fed_;
		fed_ = &recorder;
	}

	void unlink(R& recorder) noexcept {
		for (R** link = &fed_; *link != nullptr; link = &(*link)->links.feedNext) {
			if (*link == &recorder) {
				*link = recorder.links.feedNext;
				break;
			}
		}
		recorder.links.attached = false;
		recorder.links.feedNext = nullptr;
		// RELEASE: the render's last access to the recorder is before this; the interaction tier frees it after.
		recorder.links.detached.store(true, std::memory_order_release);
	}

	R* roster_ = nullptr; ///< [interaction]
	R* fed_ = nullptr;    ///< [audio]
	deluge::base::concurrency::SpscRing<Request, kQueued> toRender_;
	deluge::base::concurrency::SpscRing<R*, kQueued> fromRender_;
};

} // namespace AudioEngine
