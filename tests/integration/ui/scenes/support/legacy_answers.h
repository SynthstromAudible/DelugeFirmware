#pragma once

/// @file
/// @brief The legacy instrument clip view's answers a spec compares against, frozen under
///        `tests/golden/ui/instrument_clip_oracle/<name>.tsv` before the view is deleted.
///
/// A spec asks each answer through `answer`, naming the row (a path for the state it set up, a column for the question)
/// and how to ask legacy live. Run with `INSTRUMENT_CLIP_ORACLE_OUT=<dir>`, it asks legacy and records the row, and its
/// last example's `finish` writes `<dir>/<name>.tsv`; otherwise it reads the frozen row, and `finish` answers the rows
/// it never asked. Rows are `support/oracle_table.h`'s. The files are reference data: they change only to follow
/// upstream `main`, and the commit names the source it follows.

#include "support/oracle_table.h"
#include "ui/gfx/grid/rgb.h"

#include <charconv>
#include <cstdint>
#include <cstdlib>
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
#include <utility>
#include <vector>

namespace deluge::ui::scenes::spec {

/// @brief Where the instrument clip view's frozen answers are.
inline std::filesystem::path instrument_clip_oracle_dir() {
	return std::filesystem::path{GOLDEN_ROOT} / "ui" / "instrument_clip_oracle";
}

/// @brief One spec's frozen legacy answers: recorded from legacy when asked to, read back otherwise.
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

	/// @brief Whether this run records legacy's answers: `INSTRUMENT_CLIP_ORACLE_OUT` names a directory.
	[[nodiscard]] static bool recording() {
		const char* out = std::getenv("INSTRUMENT_CLIP_ORACLE_OUT");
		return out != nullptr && *out != '\0';
	}

	/// @brief The answer of row (@p path, @p column): @p live's, recorded, when recording; else the frozen one, or
	///        `<no row>` when there is none.
	std::string answer(std::string_view path, std::string_view column, const std::function<std::string()>& live) {
		if (!recording()) {
			return table_.value(path, column);
		}
		std::string value = live();
		const auto [entry, inserted] = recorded_.try_emplace(std::format("{}\t{}", path, column), value);
		if (!inserted && entry->second != value) {
			problems_ += std::format("{} {} answered {} and then {}\n", path, column, entry->second, value);
		}
		if (inserted) {
			order_.push_back(entry->first);
		}
		return value;
	}

	/// @brief @p n as an answer holds it.
	[[nodiscard]] static std::string text(int64_t n) { return std::to_string(n); }

	/// @brief The number @p answer holds; `INT64_MIN` when it holds none.
	[[nodiscard]] static int64_t number(std::string_view answer) {
		int64_t n = 0;
		const auto [end, ec] = std::from_chars(answer.data(), answer.data() + answer.size(), n);
		return ec == std::errc{} && end == answer.data() + answer.size() ? n : INT64_MIN;
	}

	/// @brief @p colours as an answer holds them: each `rrggbb`, a space between.
	[[nodiscard]] static std::string colours_text(std::span<const RGB> colours) {
		std::string out;
		for (const RGB& c : colours) {
			out += std::format("{}{:02x}{:02x}{:02x}", out.empty() ? "" : " ", c.r, c.g, c.b);
		}
		return out;
	}

	/// @brief The colours @p answer holds, into @p colours; those past its end left as they are.
	static void colours_parse(std::string_view answer, std::span<RGB> colours) {
		for (size_t i = 0; i < colours.size() && i * 7 + 6 <= answer.size(); i++) {
			const auto byte = [&](size_t at) {
				uint8_t v = 0;
				(void)std::from_chars(answer.data() + i * 7 + at, answer.data() + i * 7 + at + 2, v, 16);
				return v;
			};
			colours[i] = RGB{byte(0), byte(2), byte(4)};
		}
	}

	/// @brief Recording: write `<dir>/<name>.tsv` and answer what went wrong (a row answered two ways, a file that
	///        cannot be written). Reading: answer the rows nothing asked and the table's problems.
	std::string finish() {
		if (!recording()) {
			std::string out = found_ ? std::string{} : std::format("{} is missing\n", file_);
			for (const std::string& problem : table_.problems()) {
				out += problem + "\n";
			}
			return out + table_.unasked();
		}
		const std::filesystem::path path = std::filesystem::path{std::getenv("INSTRUMENT_CLIP_ORACLE_OUT")} / file_;
		std::ofstream out(path, std::ios::binary | std::ios::trunc);
		out << "# The legacy instrument clip view's answers (support/legacy_answers.h): path, question, answer.\n";
		for (const std::string& key : order_) {
			const size_t tab = key.find('\t');
			out << oracle_escape(std::string_view{key}.substr(0, tab)) << '\t'
			    << oracle_escape(std::string_view{key}.substr(tab + 1)) << '\t' << oracle_escape(recorded_.at(key))
			    << '\n';
		}
		if (!out.good()) {
			problems_ += std::format("{} could not be written\n", path.string());
		}
		return problems_;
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
	std::map<std::string, std::string, std::less<>> recorded_;
	std::vector<std::string> order_;
	std::string problems_;
};

} // namespace deluge::ui::scenes::spec
