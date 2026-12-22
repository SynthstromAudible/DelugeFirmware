#pragma once

/// @file
/// @brief Scripted song-browser ports for the scene specs: each records what it was asked and answers what the
///        example sets.

#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/bind/ports/pattern_load.h"
#include "ui/scenes/bind/ports/preset_load.h"
#include "ui/scenes/bind/ports/preset_save.h"
#include "ui/scenes/bind/ports/song_load.h"
#include "ui/scenes/bind/ports/song_preview.h"
#include "ui/scenes/bind/ports/song_save.h"

#include <algorithm>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace deluge::ui::scenes::spec {

/// @brief A song loader that loads nothing: it records each path and stays where the example puts it.
struct FakeSongLoad final : bind::SongLoad {
	std::vector<std::string> begun;
	int cancels = 0;
	bind::LoadState now = bind::LoadState::Idle;
	std::optional<int16_t> stage_failure;
	bool refuse = false;

	[[nodiscard]] std::expected<void, bind::LoadRefusal> begin(std::string_view path) override {
		if (refuse) {
			return std::unexpected(bind::LoadRefusal::InFlight);
		}
		begun.emplace_back(path);
		now = bind::LoadState::Staging;
		return {};
	}
	void cancel() override {
		++cancels;
		if (now == bind::LoadState::Staging) {
			now = bind::LoadState::Idle;
		}
	}
	[[nodiscard]] bind::LoadState state() const override { return now; }
	[[nodiscard]] std::optional<int16_t> take_stage_failure() override {
		return std::exchange(stage_failure, std::nullopt);
	}
};

/// @brief A song saver that writes nothing: it records each request, and answers the outcomes queued for it, one per
///        save, once the example releases them.
struct FakeSongSave final : bind::SongSave {
	std::vector<bind::SaveRequest> requests;
	std::vector<bind::SaveOutcome> answers;   ///< one per save, in order; the last repeats
	std::optional<bind::SaveOutcome> pending; ///< the running save's answer, until `land()`
	bool overdubs = false;
	std::string dir = "SONGS";
	std::string name = "SONG001";
	std::vector<std::string> folders_made;

	[[nodiscard]] std::expected<void, bind::SaveRefusal> save(const bind::SaveRequest& request) override {
		if (pending.has_value()) {
			return std::unexpected(bind::SaveRefusal::InFlight);
		}
		if (overdubs) {
			return std::unexpected(bind::SaveRefusal::OverdubsPending);
		}
		requests.push_back(request);
		pending = answers.empty() ? bind::SaveOutcome{} : answers[std::min(requests.size(), answers.size()) - 1];
		return {};
	}
	/// @brief The running save ends with its answer, as the saver's last step would.
	void land() { landed_ = std::exchange(pending, std::nullopt); }
	[[nodiscard]] std::optional<bind::SaveOutcome> take_outcome() override {
		return std::exchange(landed_, std::nullopt);
	}
	[[nodiscard]] bool in_flight() const override { return pending.has_value(); }
	[[nodiscard]] bool overdubs_pending() const override { return overdubs; }
	[[nodiscard]] std::string_view song_dir() const override { return dir; }
	[[nodiscard]] std::string_view song_name() const override { return name; }
	[[nodiscard]] std::string_view song_extension() const override { return ".XML"; }
	[[nodiscard]] std::string_view save_extension() const override { return ".json"; }
	void request_make_folder(std::string_view path) override {
		folders_made.emplace_back(path);
		folder_answer = folder_error.has_value() ? std::expected<void, int16_t>{std::unexpected(*folder_error)}
		                                         : std::expected<void, int16_t>{};
	}
	[[nodiscard]] std::optional<std::expected<void, int16_t>> take_make_folder() override {
		if (folder_polls > 0) {
			--folder_polls;
			return std::nullopt;
		}
		return std::exchange(folder_answer, std::nullopt);
	}
	std::optional<int16_t> folder_error;                       ///< what the next folder made answers; none: made
	int folder_polls = 0;                                      ///< polls that answer "still being made" first
	std::optional<std::expected<void, int16_t>> folder_answer; ///< the answer `take_make_folder` hands over

private:
	std::optional<bind::SaveOutcome> landed_;
};

/// @brief A preview reader that reads nothing: it records each path, and answers what the example sets.
/// @brief A preset saver that records each save and answers from `answers`, as `FakeSongSave` does.
struct FakePresetSave final : bind::PresetSave {
	std::vector<bind::SaveRequest> requests;
	std::vector<bind::SaveOutcome> answers;   ///< one per save, in order; the last repeats
	std::optional<bind::SaveOutcome> pending; ///< the running save's answer, until `land()`
	std::string name = "BASS";
	std::string dir = "SYNTHS";
	std::vector<std::string> folders_made;

	[[nodiscard]] std::expected<void, bind::SaveRefusal> save(const bind::SaveRequest& request) override {
		if (pending.has_value()) {
			return std::unexpected(bind::SaveRefusal::InFlight);
		}
		requests.push_back(request);
		pending = answers.empty() ? bind::SaveOutcome{} : answers[std::min(requests.size(), answers.size()) - 1];
		return {};
	}
	/// @brief The running save ends with its answer.
	void land() { landed_ = std::exchange(pending, std::nullopt); }
	[[nodiscard]] std::optional<bind::SaveOutcome> take_outcome() override {
		return std::exchange(landed_, std::nullopt);
	}
	[[nodiscard]] bool in_flight() const override { return pending.has_value(); }
	[[nodiscard]] std::string_view target_name() const override { return name; }
	[[nodiscard]] std::string_view target_dir() const override { return dir; }
	[[nodiscard]] std::string_view extension() const override { return ".XML"; }
	void request_make_folder(std::string_view path) override {
		folders_made.emplace_back(path);
		folder_answer = folder_error.has_value() ? std::expected<void, int16_t>{std::unexpected(*folder_error)}
		                                         : std::expected<void, int16_t>{};
	}
	[[nodiscard]] std::optional<std::expected<void, int16_t>> take_make_folder() override {
		if (folder_polls > 0) {
			--folder_polls;
			return std::nullopt;
		}
		return std::exchange(folder_answer, std::nullopt);
	}
	std::optional<int16_t> folder_error;                       ///< what the next folder made answers; none: made
	int folder_polls = 0;                                      ///< polls that answer "still being made" first
	std::optional<std::expected<void, int16_t>> folder_answer; ///< the answer `take_make_folder` hands over

private:
	std::optional<bind::SaveOutcome> landed_;
};

/// @brief A pattern loader that records each request and ends a read only when the example says (`land`).
struct FakePatternLoad final : bind::PatternLoad {
	bind::PatternRow bound_row = bind::PatternRow::Melodic;
	bind::PasteMode bound_mode = bind::PasteMode::Plain;
	bool mode_set = false;                       ///< what `ui_mode_set` answers
	std::vector<std::string> calls;              ///< every request, as `name(path)` or `name`, in order
	std::optional<bind::PatternOutcome> running; ///< the read out, until `land`

	[[nodiscard]] bind::PatternRow row() const override { return bound_row; }
	[[nodiscard]] bind::PasteMode mode() const override { return bound_mode; }
	void begin() override { calls.emplace_back("begin"); }
	void preview(std::string_view path) override {
		calls.emplace_back("preview(" + std::string{path} + ")");
		running = bind::PatternOutcome{.preview = true};
	}
	void paste(std::string_view path) override {
		calls.emplace_back("paste(" + std::string{path} + ")");
		running = bind::PatternOutcome{.preview = false};
	}
	void scrolled() override { calls.emplace_back("scrolled"); }
	void undo_all() override { calls.emplace_back("undo_all"); }
	void cancel_preview() override {
		calls.emplace_back("cancel_preview");
		if (running.has_value() && running->preview) {
			running.reset();
		}
	}
	void audition() override { calls.emplace_back("audition"); }
	[[nodiscard]] bool in_flight() const override { return running.has_value(); }
	[[nodiscard]] std::optional<bind::PatternOutcome> take_outcome() override {
		return std::exchange(landed_, std::nullopt);
	}
	[[nodiscard]] bool ui_mode_set() const override { return mode_set; }

	/// @brief The read out ends, with @p with_error when given.
	void land(std::optional<int16_t> with_error = std::nullopt) {
		if (running.has_value()) {
			running->error = with_error;
		}
		landed_ = std::exchange(running, std::nullopt);
	}

private:
	std::optional<bind::PatternOutcome> landed_;
};

/// @brief A preset loader that records each request and ends a load only when the example says (`land`).
struct FakePresetLoad final : bind::PresetLoad {
	bind::PresetLoadRow bound_row = bind::PresetLoadRow::Synth;
	bind::PresetOpening opens{.dir = "SYNTHS", .search_name = "SYNT000.XML"};
	bool type_changes = true;       ///< what `can_change_type` answers for another type
	bool cv_changes = true;         ///< what `change_to_cv` answers
	bool shows_audition = false;    ///< what `root_shows_audition` answers
	bool mode_set = false;          ///< what `ui_mode_set` answers
	std::optional<int16_t> error;   ///< what `current_error` answers
	std::vector<std::string> calls; ///< every request, as `name(target)`, in order
	std::vector<bind::LoadTarget> targets;
	std::optional<bind::PresetLoadOutcome> running; ///< the load out, until `land`
	uint32_t next_ticket = 1;
	bool committing = false;

	[[nodiscard]] bind::PresetLoadRow row() const override { return bound_row; }
	void begin() override { calls.emplace_back("begin"); }
	[[nodiscard]] bind::PresetOpening opening(bind::PresetType /*type*/) const override { return opens; }
	bind::FolderListing* shown_listing = nullptr; ///< what `show_listing` was last given
	void show_listing(bind::FolderListing* listing) override { shown_listing = listing; }
	void arrived(bool has_selection) override { calls.emplace_back(has_selection ? "arrived" : "arrived(none)"); }
	[[nodiscard]] bool can_change_type(bind::PresetType type) const override {
		return type != current_type_ && type_changes;
	}
	void set_type(bind::PresetType type) override {
		current_type_ = type;
		calls.emplace_back("type");
	}
	bool change_to_cv() override {
		calls.emplace_back("cv");
		return cv_changes;
	}
	uint32_t scroll_load(const bind::LoadTarget& target) override {
		record("load", target);
		running = bind::PresetLoadOutcome{.end = bind::LoadEnd::Loaded};
		return next_ticket++;
	}
	void commit(const bind::LoadTarget& target) override {
		record("commit", target);
		running = bind::PresetLoadOutcome{.end = bind::LoadEnd::Committed};
		committing = true;
	}
	void clone(const bind::LoadTarget& target) override {
		record("clone", target);
		running = bind::PresetLoadOutcome{.end = bind::LoadEnd::Cloned};
		committing = true;
	}
	bool cancel(uint32_t /*ticket*/) override {
		calls.emplace_back("cancel");
		return std::exchange(running, std::nullopt).has_value();
	}
	void end() override { calls.emplace_back("end"); }
	void cancel_loads() override {
		calls.emplace_back("cancel_loads");
		running.reset();
		committing = false;
	}
	void revert(const bind::LoadTarget& at) override { record("revert", at); }
	[[nodiscard]] bool in_flight() const override { return running.has_value(); }
	[[nodiscard]] bool commit_in_flight() const override { return committing; }
	[[nodiscard]] std::optional<bind::PresetLoadOutcome> take_outcome() override {
		return std::exchange(landed_, std::nullopt);
	}
	[[nodiscard]] std::optional<int16_t> current_error() const override { return error; }
	[[nodiscard]] bool ui_mode_set() const override { return mode_set; }
	[[nodiscard]] bool root_shows_audition() const override { return shows_audition; }
	void audition(uint8_t y, int32_t velocity) override {
		calls.emplace_back(std::string{"audition("} + std::to_string(y) + (velocity > 0 ? ",down)" : ",up)"));
	}
	void vertical(int32_t offset) override { calls.emplace_back("vertical(" + std::to_string(offset) + ")"); }
	std::optional<bind::ClipSidebar> sidebar; ///< what `clip_sidebar` answers
	[[nodiscard]] std::optional<bind::ClipSidebar> clip_sidebar() override { return sidebar; }

	/// @brief The load out ends, with @p with_error when given.
	void land(std::optional<int16_t> with_error = std::nullopt) {
		if (running.has_value()) {
			running->error = with_error;
		}
		landed_ = std::exchange(running, std::nullopt);
		committing = false;
	}

private:
	void record(const char* what, const bind::LoadTarget& target) {
		calls.push_back(std::string{what} + "(" + target.name + ")");
		targets.push_back(target);
	}
	bind::PresetType current_type_ = bind::PresetType::Synth;
	std::optional<bind::PresetLoadOutcome> landed_;
};

struct FakeSongPreview final : bind::SongPreview {
	std::vector<std::string> requested;
	std::optional<std::expected<bind::PreviewPads, int16_t>> answer;

	bool reading = false; ///< a request is out and `answer` not yet given

	void request(std::string_view path) override {
		requested.emplace_back(path);
		reading = !path.empty();
	}
	[[nodiscard]] std::optional<std::expected<bind::PreviewPads, int16_t>> take() override {
		if (answer.has_value()) {
			reading = false;
		}
		return std::exchange(answer, std::nullopt);
	}
	[[nodiscard]] bool pending() const override { return reading || answer.has_value(); }
};

} // namespace deluge::ui::scenes::spec
