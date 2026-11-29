#pragma once

/// @file
/// @brief Scripted song-browser ports for the scene specs: each records what it was asked and answers what the
///        example sets.

#include "ui/scenes/bind/ports/preset_save.h"
#include "ui/scenes/bind/ports/song_load.h"
#include "ui/scenes/bind/ports/song_preview.h"
#include "ui/scenes/bind/ports/song_save.h"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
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
	[[nodiscard]] std::expected<void, int16_t> make_folder(std::string_view path) override {
		folders_made.emplace_back(path);
		return {};
	}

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
	[[nodiscard]] std::expected<void, int16_t> make_folder(std::string_view path) override {
		folders_made.emplace_back(path);
		return {};
	}

private:
	std::optional<bind::SaveOutcome> landed_;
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
