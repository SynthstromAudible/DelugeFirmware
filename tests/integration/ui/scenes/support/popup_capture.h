#pragma once

/// @file
/// @brief Every popup the code under test raises, whichever way it reaches the screen: a notice (which the shell's
///        popup scene then shows) or a `Popup` action in a scene's `Result`. A spec asserts on what the user would see
///        (`seen`), so a port that moves a popup from one route to the other keeps its spec; `events` keeps the route
///        for the few specs that pin one.
///
/// A `PopupCapture` installs itself for its scope: every notice is shown to it as it is pushed
/// (`notify::set_notice_observer`), whoever drains the queue later. One capture is active at a time; a nested one takes
/// over and gives the outer one back when it goes.

#include "base/notify/notice_queue.h"
#include "ui/scenes/l10n_bridge.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
import deluge.ui.shell.scene;

namespace deluge::ui::scenes::spec {

/// @brief One popup event.
struct PopupEvent {
	/// What the user sees happen.
	enum class Kind : uint8_t {
		POPUP,               ///< A popup that goes by itself (a notice's `Text`, a scene's `Popup` action).
		PERSISTENT,          ///< A popup that stays until something removes it (a persistent `Text` notice).
		NOTIFICATION,        ///< The one-line banner: its title, a newline, its value.
		ERROR_CODE,          ///< An error's popup, by its code.
		CANCEL,              ///< A popup taken down.
		CANCEL_NOTIFICATION, ///< The banner taken down, if one is up.
		WORKING,             ///< The working animation, with its text.
		CLEAR_WORKING,       ///< The working animation taken down.
		CONSOLE,             ///< A console line.
	};
	/// The way it reached the screen.
	enum class Route : uint8_t { NOTICE, ACTION };

	Kind kind = Kind::POPUP;
	std::string text;
	Route route = Route::NOTICE;

	/// @return The event as the user sees it, its route left out: `"<kind>: <text>"`.
	[[nodiscard]] std::string seen() const {
		static constexpr std::array<const char*, 10> kNames{"popup",   "persistent",    "notification", "error",
		                                                    "cancel",  "cancel banner", "working",      "cleared",
		                                                    "console", "freeze"};
		return std::string{kNames.at(static_cast<uint8_t>(kind))} + ": " + text;
	}
};

/// @brief Records every popup event while it is in scope. See the file docstring.
class PopupCapture {
public:
	/// What the capture keeps.
	enum class Mode : uint8_t {
		RECORD, ///< Every event.
		QUIET,  ///< Nothing, for one scope.
	};

	explicit PopupCapture(Mode mode = Mode::RECORD) : mode_(mode), outer_(active()) {
		active() = this;
		deluge::base::notify::set_notice_observer(&observe);
	}
	PopupCapture(const PopupCapture&) = delete;
	PopupCapture& operator=(const PopupCapture&) = delete;
	~PopupCapture() {
		active() = outer_;
		deluge::base::notify::set_notice_observer(outer_ != nullptr ? &observe : nullptr);
	}

	/// @brief Record the `Popup` actions in @p r, a scene's answer the spec handled itself.
	void take(const deluge::ui::shell::Result& r) {
		for (const deluge::ui::shell::Action& a : r.actions) {
			if (a.kind == deluge::ui::shell::Action::Kind::Popup) {
				add(PopupEvent::Kind::POPUP, string_text(a.popup_string), PopupEvent::Route::ACTION);
			}
		}
	}

	/// @brief Record a popup the shell put up from a scene's `Popup` action, read off the shell by a spec that drives
	///        the scene through one. A popup the shell shows for a notice recorded as it was pushed, in this step or an
	///        earlier one, is that notice, not a popup of its own.
	void shown(std::string text) {
		if (std::exchange(unshown_, std::nullopt) == text) {
			return;
		}
		add(PopupEvent::Kind::POPUP, std::move(text), PopupEvent::Route::ACTION);
	}
	/// @return Every event, in the order it happened.
	[[nodiscard]] const std::vector<PopupEvent>& events() const { return events_; }

	/// @return Each event as the user sees it (`PopupEvent::seen`), in order.
	[[nodiscard]] std::vector<std::string> seen() const {
		std::vector<std::string> out;
		out.reserve(events_.size());
		for (const PopupEvent& e : events_) {
			out.push_back(e.seen());
		}
		return out;
	}

	/// @return `seen()`, one event per line.
	[[nodiscard]] std::string seen_text() const {
		std::string out;
		for (const PopupEvent& e : events_) {
			out += e.seen();
			out += '\n';
		}
		return out;
	}

	/// @return How many events so far are of @p kind, whichever way they came.
	[[nodiscard]] size_t count(PopupEvent::Kind kind) const {
		return static_cast<size_t>(std::ranges::count(events_, kind, &PopupEvent::kind));
	}

	/// @return The text of the latest event of @p kind, or nothing if there is none.
	[[nodiscard]] std::optional<std::string> last(PopupEvent::Kind kind) const {
		for (auto e = events_.rbegin(); e != events_.rend(); ++e) {
			if (e->kind == kind) {
				return e->text;
			}
		}
		return std::nullopt;
	}

	/// @return The text of the latest popup, gone by itself or staying (`POPUP`, `PERSISTENT`), or empty if there is
	///        none.
	[[nodiscard]] std::string last_popup() const {
		for (auto e = events_.rbegin(); e != events_.rend(); ++e) {
			if (e->kind == PopupEvent::Kind::POPUP || e->kind == PopupEvent::Kind::PERSISTENT) {
				return e->text;
			}
		}
		return {};
	}

	/// @return Whether the working animation is up: the latest `WORKING` came after the latest `CLEAR_WORKING`.
	[[nodiscard]] bool working() const {
		for (auto e = events_.rbegin(); e != events_.rend(); ++e) {
			if (e->kind == PopupEvent::Kind::WORKING || e->kind == PopupEvent::Kind::CLEAR_WORKING) {
				return e->kind == PopupEvent::Kind::WORKING;
			}
		}
		return false;
	}

	/// @brief Forget every event so far.
	void clear() { events_.clear(); }

private:
	/// @brief The capture notices are shown to: the innermost in scope.
	static PopupCapture*& active() {
		static PopupCapture* capture = nullptr;
		return capture;
	}

	/// @brief A notice pushed, recorded as the event the shell shows it as. A popped one is already recorded.
	static void observe(const deluge::base::notify::Notice& n, deluge::base::notify::NoticeTurn turn) {
		PopupCapture* capture = active();
		if (capture == nullptr || turn != deluge::base::notify::NoticeTurn::Pushed) {
			return;
		}
		PopupEvent e = event_of(n);
		if (e.kind == PopupEvent::Kind::POPUP || e.kind == PopupEvent::Kind::PERSISTENT) {
			capture->unshown_ = e.text;
		}
		else if (e.kind == PopupEvent::Kind::ERROR_CODE) {
			capture->unshown_ = std::string{deluge::ui::scenes::error_lookup(n.error_code)};
		}
		else if (e.kind == PopupEvent::Kind::CANCEL) {
			capture->unshown_.reset();
		}
		capture->add(e.kind, std::move(e.text), PopupEvent::Route::NOTICE);
	}

	/// @return @p n as the event the user sees, its route left to the caller.
	static PopupEvent event_of(const deluge::base::notify::Notice& n) {
		using deluge::base::notify::Notice;
		const std::string text = n.string_id != 0 ? string_text(n.string_id) : std::string{n.text};
		switch (n.kind) {
		case Notice::Kind::Error:
			return {.kind = PopupEvent::Kind::ERROR_CODE, .text = std::to_string(n.error_code)};
		case Notice::Kind::Text:
			return {.kind = n.persistent ? PopupEvent::Kind::PERSISTENT : PopupEvent::Kind::POPUP, .text = text};
		case Notice::Kind::Console:
			return {.kind = PopupEvent::Kind::CONSOLE, .text = text};
		case Notice::Kind::Working:
			return {.kind = PopupEvent::Kind::WORKING, .text = text};
		case Notice::Kind::ClearWorking:
			return {.kind = PopupEvent::Kind::CLEAR_WORKING};
		case Notice::Kind::CancelPopup:
			return {.kind = PopupEvent::Kind::CANCEL};
		case Notice::Kind::Notification:
			return {.kind = PopupEvent::Kind::NOTIFICATION,
			        .text = banner(n.notification_title(), n.notification_value())};
		case Notice::Kind::CancelNotification:
			return {.kind = PopupEvent::Kind::CANCEL_NOTIFICATION};
		}
		return {};
	}

	/// @return The English text of l10n string @p id, or of the engine message it names.
	static std::string string_text(uint16_t id) { return std::string{deluge::ui::scenes::text_lookup(id)}; }

	/// @return A banner as an event's text: the title, a newline, the value.
	static std::string banner(std::string_view title, std::string_view value) {
		return std::string{title} + "\n" + std::string{value};
	}

	void add(PopupEvent::Kind kind, std::string text, PopupEvent::Route route) {
		if (mode_ == Mode::RECORD) {
			events_.push_back(PopupEvent{.kind = kind, .text = std::move(text), .route = route});
		}
	}

	Mode mode_;
	PopupCapture* outer_;
	std::vector<PopupEvent> events_;
	/// The text of the popup or error notice pushed last and not yet read off the shell by `shown`: the shell shows
	/// only the latest, a newer one updating it in place and a cancel taking it down. Kept across `clear`, since the
	/// shell may show it a step after the push.
	std::optional<std::string> unshown_;
};

} // namespace deluge::ui::scenes::spec
