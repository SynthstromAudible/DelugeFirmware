#pragma once
/// @file
/// @brief The arranger's frozen facts beside its frames (`tests/golden/ui/arranger_oracle_facts.txt`): what legacy's
///        arranger answered where a spec compared the scene with it outside the frames (a transition's state after
///        each input and frame, the transport's flags at each tick, the screen a stem export or a held track drew, the
///        sidebar and tick squares under the automation view's arranger context). One fact a line, its key, a tab, its
///        value; a list's items are keyed `<list>/<index>`; a screen's bytes are hex.

#include "support/differential/frozen.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace deluge::ui::test::arranger {

/// @return The frozen facts by key, read once.
[[nodiscard]] inline const std::map<std::string, std::string, std::less<>>& frozen_facts() {
	static const std::map<std::string, std::string, std::less<>> facts = [] {
		std::map<std::string, std::string, std::less<>> out;
		const std::optional<std::string> text =
		    differential::read_file(std::filesystem::path{GOLDEN_ROOT} / "ui" / "arranger_oracle_facts.txt");
		if (!text) {
			return out;
		}
		std::string_view rest{*text};
		while (!rest.empty()) {
			const size_t end = rest.find('\n');
			const std::string_view line = rest.substr(0, end);
			rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
			if (const size_t tab = line.find('\t'); tab != std::string_view::npos) {
				out.emplace(std::string{line.substr(0, tab)}, std::string{line.substr(tab + 1)});
			}
		}
		return out;
	}();
	return facts;
}

/// @return The fact @p key, or a text naming it as missing, which no answer equals.
[[nodiscard]] inline std::string frozen_fact(std::string_view key) {
	const auto& facts = frozen_facts();
	const auto it = facts.find(key);
	return it != facts.end() ? it->second : std::format("<no frozen fact {}>", key);
}

/// @return The items of the list @p name, in order: `<name>/0` on until an index is missing.
[[nodiscard]] inline std::vector<std::string> frozen_fact_list(std::string_view name) {
	const auto& facts = frozen_facts();
	std::vector<std::string> out;
	for (size_t i = 0;; ++i) {
		const auto it = facts.find(std::format("{}/{}", name, i));
		if (it == facts.end()) {
			return out;
		}
		out.push_back(it->second);
	}
}

/// @return @p bytes as the facts' hex.
[[nodiscard]] inline std::string fact_hex(std::string_view bytes) {
	std::string out;
	out.reserve(bytes.size() * 2);
	for (const char c : bytes) {
		out += std::format("{:02x}", static_cast<uint8_t>(c));
	}
	return out;
}

/// @return @p bytes as the facts' hex.
[[nodiscard]] inline std::string fact_hex(const std::vector<uint8_t>& bytes) {
	return fact_hex(std::string_view{reinterpret_cast<const char*>(bytes.data()), bytes.size()});
}

} // namespace deluge::ui::test::arranger
