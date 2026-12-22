#pragma once

#include "ui/scenes/browser/browser_scene.h"

#include <optional>
#include <utility>
#include <vector>

/// @file
/// @brief A browser host that performs nothing and records what the browser asks for, for the scenes' own specs.

namespace deluge::ui::scenes::spec {

/// @brief A `BrowserHost` that records each request and performs none: an example reads what the browser asked for
///        and answers it by hand through `BrowserScene`'s answer methods, as the application's host would.
class FakeBrowserHost final : public deluge::ui::scenes::browser::BrowserHost {
public:
	void perform(const deluge::ui::scenes::browser::BrowserChoice& choice) override { performed_.push_back(choice); }
	void preview(const deluge::ui::scenes::browser::PreviewRequest& request) override { previews_.push_back(request); }
	/// @return Whether the visit opened: not when one is open already (visit_open()).
	bool open_visit() override {
		++visit_opens_;
		return !std::exchange(visit_open_, true);
	}
	void close_visit(deluge::ui::scenes::browser::VisitEnd end) override {
		visit_open_ = false;
		visit_ends_.push_back(end);
	}
	/// @brief Whether a visit is open: one open_visit() opened, or one the test opened for another opener.
	void set_visit_open(bool open) { visit_open_ = open; }
	/// @return How many times open_visit() was called since the last clear.
	[[nodiscard]] int visit_opens() const { return visit_opens_; }
	/// @return Each close_visit()'s end since the last clear, in order.
	[[nodiscard]] const std::vector<deluge::ui::scenes::browser::VisitEnd>& visit_ends() const { return visit_ends_; }

	/// @brief The last preview asked for since the last take or clear, once; nothing when none was.
	std::optional<deluge::ui::scenes::browser::PreviewRequest> take_preview() {
		if (previews_.empty()) {
			return std::nullopt;
		}
		std::optional<deluge::ui::scenes::browser::PreviewRequest> last{std::move(previews_.back())};
		previews_.clear();
		return last;
	}

	/// @brief The last choice performed since the last take or clear, once; nothing when none was.
	std::optional<deluge::ui::scenes::browser::BrowserChoice> take_choice() {
		if (performed_.empty()) {
			return std::nullopt;
		}
		std::optional<deluge::ui::scenes::browser::BrowserChoice> last{std::move(performed_.back())};
		performed_.clear();
		return last;
	}
	/// @brief Every choice performed since the last take or clear, in order.
	[[nodiscard]] const std::vector<deluge::ui::scenes::browser::BrowserChoice>& performed() const {
		return performed_;
	}
	/// @brief Forget every request.
	void clear() {
		performed_.clear();
		previews_.clear();
		visit_ends_.clear();
		visit_opens_ = 0;
		visit_open_ = false;
	}

private:
	std::vector<deluge::ui::scenes::browser::BrowserChoice> performed_{};
	std::vector<deluge::ui::scenes::browser::PreviewRequest> previews_{};
	std::vector<deluge::ui::scenes::browser::VisitEnd> visit_ends_{};
	int visit_opens_{0};
	bool visit_open_{false};
};

/// @brief The process's one fake host. A scenes spec runs one file per process, so one instance serves its examples.
inline FakeBrowserHost& fake_browser_host() {
	static FakeBrowserHost host;
	return host;
}

/// @brief Hand the browser's requests to a host for this object's lifetime, putting back what was installed before.
class UseBrowserHost {
public:
	explicit UseBrowserHost(deluge::ui::scenes::browser::BrowserHost& host)
	    : saved_(deluge::ui::scenes::browser::browser_scene().installed_host()) {
		deluge::ui::scenes::browser::browser_scene().set_host(&host);
	}
	~UseBrowserHost() { deluge::ui::scenes::browser::browser_scene().set_host(saved_); }
	UseBrowserHost(const UseBrowserHost&) = delete;
	UseBrowserHost& operator=(const UseBrowserHost&) = delete;

private:
	deluge::ui::scenes::browser::BrowserHost* saved_;
};

} // namespace deluge::ui::scenes::spec
