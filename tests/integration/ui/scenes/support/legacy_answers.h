#pragma once

/// @file
/// @brief The legacy instrument clip view's answers a spec compares against, frozen under
///        `tests/golden/ui/instrument_clip_oracle/<name>.tsv` from upstream `main`'s view.
///
/// A spec asks each answer through `answer`, naming the row (a path for the state it set up, a column for the
/// question), and its last example's `finish` answers the rows it never asked. Rows are `support/oracle_table.h`'s.
/// The files are reference data: they change only to follow upstream `main`, and the commit names the source it
/// follows.

#include "support/oracle_table.h"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

import deluge.ui.gfx.color;

namespace deluge::ui::scenes::spec {

/// @brief Where the instrument clip view's frozen answers are.
inline std::filesystem::path instrument_clip_oracle_dir() {
	return std::filesystem::path{GOLDEN_ROOT} / "ui" / "instrument_clip_oracle";
}

/// @brief One spec's frozen legacy answers.
class LegacyAnswers {
public:
	/// @brief `<name>.tsv`'s answers, read once per process.
	static LegacyAnswers& named(std::string_view name) {
		static std::map<std::string, std::unique_ptr<LegacyAnswers>, std::less<>> loaded;
		if (const auto found = loaded.find(name); found != loaded.end()) {
			return *found->second;
		}
		auto answers = std::unique_ptr<LegacyAnswers>(new LegacyAnswers(name));
		return *loaded.emplace(std::string{name}, std::move(answers)).first->second;
	}

	/// @brief The answer of row (@p path, @p column): the frozen one, or `<no row>` when there is none.
	std::string answer(std::string_view path, std::string_view column) { return table_.value(path, column); }

	/// @brief The number @p answer holds; `INT64_MIN` when it holds none.
	[[nodiscard]] static int64_t number(std::string_view answer) {
		int64_t n = 0;
		const auto [end, ec] = std::from_chars(answer.data(), answer.data() + answer.size(), n);
		return ec == std::errc{} && end == answer.data() + answer.size() ? n : INT64_MIN;
	}

	/// @brief The colours @p answer holds, into @p colours; those past its end left as they are.
	static void colours_parse(std::string_view answer, std::span<gfx::Color> colours) {
		for (size_t i = 0; i < colours.size() && i * 7 + 6 <= answer.size(); i++) {
			const auto byte = [&](size_t at) {
				uint8_t v = 0;
				(void)std::from_chars(answer.data() + i * 7 + at, answer.data() + i * 7 + at + 2, v, 16);
				return v;
			};
			colours[i] = gfx::Color{byte(0), byte(2), byte(4)};
		}
	}

	/// @brief What went wrong: a missing file, the table's problems, and the rows nothing asked.
	std::string finish() {
		std::string out = found_ ? std::string{} : std::format("{} is missing\n", file_);
		for (const std::string& problem : table_.problems()) {
			out += problem + "\n";
		}
		return out + table_.unasked();
	}

	/// @brief How many rows the frozen table holds.
	[[nodiscard]] size_t size() const { return table_.size(); }

private:
	explicit LegacyAnswers(std::string_view name) : file_(std::string{name} + ".tsv") {
		std::ifstream in(instrument_clip_oracle_dir() / file_);
		found_ = in.good();
		std::stringstream text;
		text << in.rdbuf();
		table_ = OracleTable::parse(text.str());
	}

	std::string file_;
	bool found_ = false;
	OracleTable table_;
};

} // namespace deluge::ui::scenes::spec
