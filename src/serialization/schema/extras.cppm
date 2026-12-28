/// @file
/// @brief The keys a document held that a record's schema does not know, kept to be written back.
export module deluge.serialization.schema:extras;

import std;
import deluge.serialization.value;

export namespace deluge::serialization::schema {

/// @brief The keys a document held that a record's schema does not know, in the order read, kept so that saving never
/// drops what the firmware does not understand. A pointer wide, and empty unless a document held such keys.
///
/// Identities (addresses, targets, MIDI commands) hold none: their schemas describe them as closed records, so an
/// equality that identifies one never compares kept keys.
class Extras {
public:
	using Entry = std::pair<std::string, Value>;

	Extras() = default;
	constexpr Extras(const Extras& other) : entries_{copy_of(other)} {}
	constexpr Extras& operator=(const Extras& other) {
		if (this != &other) {
			entries_ = copy_of(other);
		}
		return *this;
	}
	Extras(Extras&&) noexcept = default;
	Extras& operator=(Extras&&) noexcept = default;
	~Extras() = default;

	/// @brief Whether nothing is kept.
	/// @return True when no unknown key was read.
	[[nodiscard]] constexpr bool empty() const { return entries_ == nullptr; }
	/// @brief The kept entries, in the order read.
	/// @return The entries.
	[[nodiscard]] constexpr std::span<const Entry> entries() const {
		return entries_ != nullptr ? std::span<const Entry>{*entries_} : std::span<const Entry>{};
	}
	/// @brief Whether an entry is kept at @p key.
	/// @param key The key.
	/// @return True when one is.
	[[nodiscard]] constexpr bool holds(std::string_view key) const {
		return std::ranges::any_of(entries(), [&](const Entry& entry) { return entry.first == key; });
	}
	/// @brief Keep @p value at @p key, in place of an entry already kept there.
	/// @param key   The key.
	/// @param value The value, as the document held it.
	constexpr void keep(std::string key, Value value) {
		if (entries_ == nullptr) {
			entries_ = std::make_unique<std::vector<Entry>>();
		}
		const auto held = std::ranges::find(*entries_, key, &Entry::first);
		if (held != entries_->end()) {
			held->second = std::move(value);
			return;
		}
		entries_->emplace_back(std::move(key), std::move(value));
	}

	/// @brief Forget the entry kept at @p key; the store is freed when it empties.
	/// @param key The key.
	/// @return Whether one was kept.
	constexpr bool erase(std::string_view key) {
		if (entries_ == nullptr) {
			return false;
		}
		const auto held = std::ranges::find(*entries_, key, &Entry::first);
		if (held == entries_->end()) {
			return false;
		}
		entries_->erase(held);
		if (entries_->empty()) {
			entries_.reset();
		}
		return true;
	}

	/// @brief Equal when the same entries are kept in the same order.
	constexpr friend bool operator==(const Extras& a, const Extras& b) {
		return std::ranges::equal(a.entries(), b.entries());
	}

private:
	[[nodiscard]] static constexpr std::unique_ptr<std::vector<Entry>> copy_of(const Extras& other) {
		return other.entries_ != nullptr ? std::make_unique<std::vector<Entry>>(*other.entries_) : nullptr;
	}

	std::unique_ptr<std::vector<Entry>> entries_;
};

} // namespace deluge::serialization::schema
