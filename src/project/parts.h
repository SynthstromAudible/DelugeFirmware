#pragma once
/// @file
/// @brief Records of shared parts. A record's fields are grouped into parts, each a shared version of its own
///        (Part), and its keyed collections hold each entry as a shared version (PartMap, PartList). A copy of the
///        record shares every part; a write copies only the part it changes. restore3() puts back, part by part, what
///        a step changed, comparing versions by identity.
#include "project/containers.h"
#include "project/edit_guard.h"
#include "project/shared.h"

#include <algorithm>
#include <cstddef>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <ranges>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace deluge::project {

template <class T>
inline constexpr bool is_optional_v = false;
template <class T>
inline constexpr bool is_optional_v<std::optional<T>> = true;
/// @brief Whether @p T is a std::optional.
template <class T>
concept is_optional = is_optional_v<T>;

/// @brief Whether a default @p P can be made at compile time, so a default part shares one constant payload.
template <class P>
concept constant_default = requires { typename std::bool_constant<(P{}, true)>; };

/// @brief The constant default payload of a part of @p P.
template <class P>
requires constant_default<P>
inline constinit const Shared<P>::Immortal kDefaultPayload{};

/// @brief One part of a record: a shared version of @p P. A default part holds a default P: one constant payload,
///        which a write copies first, where P can be made at compile time.
template <class P>
class Part {
public:
	Part() : version_{fallback()} {}
	explicit Part(Shared<P> version) noexcept : version_{std::move(version)} {}
	/// @brief A part holding @p value.
	explicit Part(P value) : version_{Shared<P>::make(std::move(value))} {}

	[[nodiscard]] const P& operator*() const
	requires(!is_optional<P>)
	{
		return *version_;
	}
	[[nodiscard]] const P* operator->() const
	requires(!is_optional<P>)
	{
		return version_.get();
	}

	/// @name A part holding an optional reads as the optional does.
	/// @{
	[[nodiscard]] const auto& operator*() const
	requires is_optional<P>
	{
		return **version_;
	}
	[[nodiscard]] const auto* operator->() const
	requires is_optional<P>
	{
		return &**version_;
	}
	[[nodiscard]] explicit operator bool() const
	requires is_optional<P>
	{
		return version_->has_value();
	}
	[[nodiscard]] bool has_value() const
	requires is_optional<P>
	{
		return version_->has_value();
	}
	/// @}

	/// @name A part holding a range reads as the range.
	/// @{
	[[nodiscard]] auto begin() const
	requires std::ranges::range<const P>
	{
		return std::ranges::begin(*version_);
	}
	[[nodiscard]] auto end() const
	requires std::ranges::range<const P>
	{
		return std::ranges::end(*version_);
	}
	[[nodiscard]] std::size_t size() const
	requires std::ranges::sized_range<const P>
	{
		return std::ranges::size(*version_);
	}
	[[nodiscard]] bool empty() const
	requires std::ranges::range<const P>
	{
		return std::ranges::empty(*version_);
	}
	[[nodiscard]] const auto& operator[](std::size_t i) const
	requires std::ranges::random_access_range<const P>
	{
		return (*version_)[i];
	}
	/// @}

	/// @return The payload as a whole (the optional itself, for a part holding one).
	[[nodiscard]] const P& value() const { return *version_; }

	/// @brief The part, to write: copied first while anything else holds it.
	/// @throws The model's out-of-memory exception when the copy cannot be made; the part is then unchanged.
	[[nodiscard]] P& write() {
		if (!version_.unique()) {
			Shared<P> fresh = Shared<P>::make(*version_);
			const EditGuard guard{ModelEdit::NODES};
			version_.swap(fresh);
		}
		return version_.mutate();
	}

	/// @return The part's version, shared.
	[[nodiscard]] const Shared<P>& version() const { return version_; }

	/// @brief Equal when the payloads are.
	[[nodiscard]] bool operator==(const Part& other) const {
		return version_ == other.version_ || value() == other.value();
	}

private:
	/// @return A default payload: the constant one for a payload made at compile time, else a fresh one.
	[[nodiscard]] static Shared<P> fallback() {
		if constexpr (constant_default<P>) {
			return Shared<P>{kDefaultPayload<P>};
		}
		else {
			return Shared<P>::make();
		}
	}

	Shared<P> version_;
};

/// @return @p part's payload, to write (copied first while anything else holds it).
template <class P>
[[nodiscard]] P& payload_of(Part<P>& part) {
	return part.write();
}
/// @return @p part's payload, to read.
template <class P>
[[nodiscard]] const P& payload_of(const Part<P>& part) {
	return part.value();
}

/// @brief Entries by key, each a shared version of @p V.
template <class K, class V>
class PartMap {
	using Map = model_map<K, Shared<V>>;

public:
	/// @return @p key's entry, to read, or nullptr.
	[[nodiscard]] const V* find(const K& key) const {
		const auto it = entries_.find(key);
		return it == entries_.end() ? nullptr : it->second.get();
	}

	/// @return @p key's version, or none.
	[[nodiscard]] Shared<V> version(const K& key) const {
		const auto it = entries_.find(key);
		return it == entries_.end() ? Shared<V>{} : it->second;
	}

	/// @brief @p key's entry, to write: made when absent, copied first while anything else holds it.
	[[nodiscard]] V& write(const K& key) {
		auto it = entries_.find(key);
		if (it == entries_.end()) {
			Shared<V> made = Shared<V>::make();
			const EditGuard guard{ModelEdit::PARAM_STORE};
			it = entries_.emplace(key, std::move(made)).first;
		}
		else if (!it->second.unique()) {
			Shared<V> fresh = Shared<V>::make(*it->second);
			const EditGuard guard{ModelEdit::NODES};
			it->second.swap(fresh);
		}
		return it->second.mutate();
	}

	/// @brief @p key's entry is @p version; an empty version erases it.
	void put(const K& key, Shared<V> version) {
		if (!version) {
			erase(key);
			return;
		}
		const EditGuard guard{ModelEdit::PARAM_STORE};
		entries_.insert_or_assign(key, std::move(version));
	}

	/// @brief Drops @p key's entry.
	void erase(const K& key) {
		const auto it = entries_.find(key);
		if (it != entries_.end()) {
			const EditGuard guard{ModelEdit::PARAM_STORE};
			entries_.erase(it);
		}
	}

	/// @brief Drops every entry.
	void clear() {
		const EditGuard guard{ModelEdit::PARAM_STORE};
		entries_.clear();
	}

	[[nodiscard]] std::size_t size() const { return entries_.size(); }
	[[nodiscard]] bool empty() const { return entries_.empty(); }
	[[nodiscard]] bool contains(const K& key) const { return entries_.contains(key); }

	/// @brief Reads the entries in key order as (key, payload) pairs.
	class Iterator {
	public:
		using iterator_category = std::forward_iterator_tag;
		using value_type = std::pair<const K&, const V&>;
		using difference_type = std::ptrdiff_t;
		Iterator() = default;
		explicit Iterator(Map::const_iterator it) : it_{it} {}
		[[nodiscard]] value_type operator*() const { return {it_->first, *it_->second}; }
		Iterator& operator++() {
			++it_;
			return *this;
		}
		Iterator operator++(int) {
			Iterator was = *this;
			++it_;
			return was;
		}
		[[nodiscard]] bool operator==(const Iterator&) const = default;

	private:
		Map::const_iterator it_;
	};
	[[nodiscard]] Iterator begin() const { return Iterator{entries_.begin()}; }
	[[nodiscard]] Iterator end() const { return Iterator{entries_.end()}; }

	/// @brief Equal when they hold the same keys with equal payloads.
	[[nodiscard]] bool operator==(const PartMap& other) const {
		return std::ranges::equal(entries_, other.entries_, [](const auto& a, const auto& b) {
			return a.first == b.first && (a.second == b.second || *a.second == *b.second);
		});
	}

	/// @return The entries' versions by key, for restore3 and the byte count.
	[[nodiscard]] const Map& versions() const { return entries_; }

private:
	Map entries_;
};

/// @brief Entries kept in @p Order's order, each a shared version of @p V, found by @p Key.
template <class V, auto Key, auto Order>
class PartList {
	using Versions = model_vector<Shared<V>>;
	using KeyType = std::remove_cvref_t<decltype(std::declval<const V&>().*Key)>;

public:
	/// @return @p value's key.
	[[nodiscard]] static const KeyType& key_of(const V& value) { return value.*Key; }
	/// @return @p value's place in the order.
	[[nodiscard]] static const auto& order_of(const V& value) { return value.*Order; }

	[[nodiscard]] std::size_t size() const { return entries_.size(); }
	[[nodiscard]] bool empty() const { return entries_.empty(); }
	[[nodiscard]] const V& operator[](std::size_t i) const { return *entries_[i]; }

	/// @return The index of the entry @p key, or size() when there is none.
	[[nodiscard]] std::size_t index_of(const KeyType& key) const {
		const auto it = std::ranges::find_if(entries_, [&](const Shared<V>& e) { return (*e).*Key == key; });
		return static_cast<std::size_t>(it - entries_.begin());
	}

	/// @return The entry @p key, to read, or nullptr.
	[[nodiscard]] const V* find(const KeyType& key) const {
		const std::size_t at = index_of(key);
		return at == entries_.size() ? nullptr : entries_[at].get();
	}

	/// @return The entry @p key, to write (copied first while anything else holds it), or nullptr. A write that
	///         moves it out of order is followed by sort().
	[[nodiscard]] V* write(const KeyType& key) {
		const std::size_t at = index_of(key);
		return at == entries_.size() ? nullptr : &write_at(at);
	}

	/// @return The entry at @p i, to write: copied first while anything else holds it.
	[[nodiscard]] V& write_at(std::size_t i) {
		Shared<V>& entry = entries_[i];
		if (!entry.unique()) {
			Shared<V> fresh = Shared<V>::make(*entry);
			const EditGuard guard{ModelEdit::NODES};
			entry.swap(fresh);
		}
		return entry.mutate();
	}

	/// @brief Inserts @p value in order, after any entry of the same order.
	void insert(V value) {
		Shared<V> made = Shared<V>::make(std::move(value));
		insert_version(std::move(made));
	}

	/// @brief Inserts the version @p version in order.
	void insert_version(Shared<V> version) {
		const auto at =
		    std::ranges::upper_bound(entries_, (*version).*Order, {}, [](const Shared<V>& e) { return (*e).*Order; });
		const EditGuard guard{ModelEdit::NODES};
		entries_.insert(at, std::move(version));
	}

	/// @brief Erases the entry at @p i.
	void erase_at(std::size_t i) {
		const EditGuard guard{ModelEdit::NODES};
		entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(i));
	}

	/// @brief Erases the entry @p key, when there is one.
	void erase(const KeyType& key) {
		const std::size_t at = index_of(key);
		if (at != entries_.size()) {
			erase_at(at);
		}
	}

	/// @brief Puts the entries back in order after a write moved one.
	void sort() {
		const EditGuard guard{ModelEdit::NODES};
		std::ranges::stable_sort(entries_, {}, [](const Shared<V>& e) { return (*e).*Order; });
	}

	/// @brief Drops every entry.
	void clear() {
		const EditGuard guard{ModelEdit::NODES};
		entries_.clear();
	}

	/// @brief Reads the entries in order.
	class Iterator {
	public:
		using iterator_category = std::forward_iterator_tag;
		using value_type = V;
		using difference_type = std::ptrdiff_t;
		using reference = const V&;
		Iterator() = default;
		explicit Iterator(Versions::const_iterator it) : it_{it} {}
		[[nodiscard]] const V& operator*() const { return **it_; }
		[[nodiscard]] const V* operator->() const { return it_->get(); }
		Iterator& operator++() {
			++it_;
			return *this;
		}
		Iterator operator++(int) {
			Iterator was = *this;
			++it_;
			return was;
		}
		[[nodiscard]] bool operator==(const Iterator&) const = default;

	private:
		Versions::const_iterator it_;
	};
	[[nodiscard]] Iterator begin() const { return Iterator{entries_.begin()}; }
	[[nodiscard]] Iterator end() const { return Iterator{entries_.end()}; }

	/// @brief Equal when they hold equal payloads in the same order.
	[[nodiscard]] bool operator==(const PartList& other) const {
		return std::ranges::equal(entries_, other.entries_,
		                          [](const Shared<V>& a, const Shared<V>& b) { return a == b || *a == *b; });
	}

	/// @return The entries' versions in order, for restore3 and the byte count.
	[[nodiscard]] const Versions& versions() const { return entries_; }

	/// @brief The entries are @p versions, in the order given (restore3 sorts first).
	void assign(Versions versions) {
		const EditGuard guard{ModelEdit::NODES};
		entries_ = std::move(versions);
	}

private:
	Versions entries_;
};

/// @brief Entries by index, each a shared version of @p V: a vector whose entries a copy shares.
template <class V>
class PartArray {
	using Versions = model_vector<Shared<V>>;

public:
	[[nodiscard]] std::size_t size() const { return entries_.size(); }
	[[nodiscard]] bool empty() const { return entries_.empty(); }
	[[nodiscard]] const V& operator[](std::size_t i) const { return *entries_[i]; }

	/// @return The entry at @p i, to write: copied first while anything else holds it.
	[[nodiscard]] V& write(std::size_t i) {
		Shared<V>& entry = entries_[i];
		if (!entry.unique()) {
			Shared<V> fresh = Shared<V>::make(*entry);
			const EditGuard guard{ModelEdit::NODES};
			entry.swap(fresh);
		}
		return entry.mutate();
	}

	/// @brief Appends @p value.
	void push_back(V value) {
		Shared<V> made = Shared<V>::make(std::move(value));
		const EditGuard guard{ModelEdit::NODES};
		entries_.push_back(std::move(made));
	}

	/// @brief Holds @p count entries of @p value.
	void assign(std::size_t count, const V& value) {
		Versions made;
		made.reserve(count);
		for (std::size_t i = 0; i < count; ++i) {
			made.push_back(Shared<V>::make(value));
		}
		assign_versions(std::move(made));
	}

	/// @brief Drops every entry.
	void clear() {
		const EditGuard guard{ModelEdit::NODES};
		entries_.clear();
	}

	/// @brief Reads the entries in order.
	class Iterator {
	public:
		using iterator_category = std::forward_iterator_tag;
		using value_type = V;
		using difference_type = std::ptrdiff_t;
		using reference = const V&;
		Iterator() = default;
		explicit Iterator(Versions::const_iterator it) : it_{it} {}
		[[nodiscard]] const V& operator*() const { return **it_; }
		[[nodiscard]] const V* operator->() const { return it_->get(); }
		Iterator& operator++() {
			++it_;
			return *this;
		}
		Iterator operator++(int) {
			Iterator was = *this;
			++it_;
			return was;
		}
		[[nodiscard]] bool operator==(const Iterator&) const = default;

	private:
		Versions::const_iterator it_;
	};
	[[nodiscard]] Iterator begin() const { return Iterator{entries_.begin()}; }
	[[nodiscard]] Iterator end() const { return Iterator{entries_.end()}; }

	/// @brief Equal when they hold equal payloads in the same order.
	[[nodiscard]] bool operator==(const PartArray& other) const {
		return std::ranges::equal(entries_, other.entries_,
		                          [](const Shared<V>& a, const Shared<V>& b) { return a == b || *a == *b; });
	}

	/// @return The entries' versions in order, for restore3 and the byte count.
	[[nodiscard]] const Versions& versions() const { return entries_; }

	/// @brief The entries are @p versions.
	void assign_versions(Versions versions) {
		const EditGuard guard{ModelEdit::NODES};
		entries_ = std::move(versions);
	}

private:
	Versions entries_;
};

/// @brief Entries held by value, kept in @p Order's order and found by @p Key: for small plain entries (an instance, a
/// kit row) a shared version each would cost more than it saves. restore3 restores them entry by entry, by value.
template <class V, auto Key, auto Order>
class KeyedList {
	using Entries = model_vector<V>;

public:
	using KeyType = std::remove_cvref_t<decltype(std::declval<const V&>().*Key)>;
	using const_iterator = Entries::const_iterator;

	/// @return @p value's key.
	[[nodiscard]] static const KeyType& key_of(const V& value) { return value.*Key; }
	/// @return @p value's place in the order.
	[[nodiscard]] static const auto& order_of(const V& value) { return value.*Order; }

	[[nodiscard]] std::size_t size() const { return entries_.size(); }
	[[nodiscard]] bool empty() const { return entries_.empty(); }
	[[nodiscard]] const V& operator[](std::size_t i) const { return entries_[i]; }
	[[nodiscard]] const_iterator begin() const { return entries_.begin(); }
	[[nodiscard]] const_iterator end() const { return entries_.end(); }

	/// @return The index of the entry @p key, or size() when there is none.
	[[nodiscard]] std::size_t index_of(const KeyType& key) const {
		return static_cast<std::size_t>(std::ranges::find(entries_, key, Key) - entries_.begin());
	}
	/// @return The entry @p key, to read, or nullptr.
	[[nodiscard]] const V* find(const KeyType& key) const {
		const std::size_t at = index_of(key);
		return at == size() ? nullptr : &entries_[at];
	}
	/// @return The entry @p key, to write, or nullptr. A write that moves it out of order is followed by sort().
	[[nodiscard]] V* write(const KeyType& key) {
		const std::size_t at = index_of(key);
		return at == size() ? nullptr : &write_at(at);
	}
	/// @return The entry at @p i, to write. A write that moves it out of order is followed by sort().
	[[nodiscard]] V& write_at(std::size_t i) {
		const EditGuard guard{ModelEdit::NODES};
		return entries_[i];
	}

	/// @brief Inserts @p value in order, after any entry of the same order.
	void insert(V value) {
		const auto at = std::ranges::upper_bound(entries_, value.*Order, {}, Order);
		const EditGuard guard{ModelEdit::NODES};
		entries_.insert(at, std::move(value));
	}
	/// @brief Erases the entry at @p i.
	void erase_at(std::size_t i) {
		const EditGuard guard{ModelEdit::NODES};
		entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(i));
	}
	/// @brief Erases the entry @p key, when there is one.
	void erase(const KeyType& key) {
		const std::size_t at = index_of(key);
		if (at != size()) {
			erase_at(at);
		}
	}
	/// @brief Puts the entries back in order after a write moved one.
	void sort() {
		const EditGuard guard{ModelEdit::NODES};
		std::ranges::stable_sort(entries_, {}, Order);
	}
	/// @brief Drops every entry.
	void clear() {
		const EditGuard guard{ModelEdit::NODES};
		entries_.clear();
	}
	/// @brief Exchanges the entries with @p other's.
	void swap(KeyedList& other) noexcept { entries_.swap(other.entries_); }
	/// @brief The entries are @p entries, put in order.
	void assign(Entries entries) {
		std::ranges::stable_sort(entries, {}, Order);
		const EditGuard guard{ModelEdit::NODES};
		entries_ = std::move(entries);
	}
	/// @return The entries in order.
	[[nodiscard]] const Entries& entries() const { return entries_; }

	bool operator==(const KeyedList&) const = default;

private:
	Entries entries_;
};

/// @brief What restore3 reports where a part the step changed has changed since.
struct RestoreClash {};

namespace parts_detail {

template <class T>
struct is_part : std::false_type {};
template <class P>
struct is_part<Part<P>> : std::true_type {};

template <class T>
struct is_part_map : std::false_type {};
template <class K, class V>
struct is_part_map<PartMap<K, V>> : std::true_type {};

template <class T>
struct is_part_array : std::false_type {};
template <class V>
struct is_part_array<PartArray<V>> : std::true_type {};

template <class T>
struct is_keyed_list : std::false_type {};
template <class V, auto Key, auto Order>
struct is_keyed_list<KeyedList<V, Key, Order>> : std::true_type {};

template <class T>
struct is_plain_map : std::false_type {};
template <class K, class V, class C, class A>
struct is_plain_map<std::map<K, V, C, A>> : std::true_type {};

template <class T>
struct is_part_list : std::false_type {};
template <class V, auto Key, auto Order>
struct is_part_list<PartList<V, Key, Order>> : std::true_type {};

/// @return What @p before, @p after and @p current, compared by @p same, restore to: nullopt for a clash, else
///         whether the result takes before's (true) or current's (false).
template <class X, class Same>
[[nodiscard]] std::optional<bool> takes_before(const X& before, const X& after, const X& current, Same same) {
	if (same(before, after)) {
		return false;
	}
	if (same(current, after) || same(current, before)) {
		return true;
	}
	return std::nullopt;
}

/// @brief A part: before's version where the step changed it.
template <class P>
[[nodiscard]] bool restore_member(const Part<P>& before, const Part<P>& after, const Part<P>& current,
                                  Part<P>& result) {
	const auto take = takes_before(before.version(), after.version(), current.version(),
	                               [](const auto& x, const auto& y) { return x == y; });
	if (take && *take) {
		result = before;
	}
	return take.has_value();
}

/// @brief A map: key by key, before's entry (or its absence) where the step changed it.
template <class K, class V>
[[nodiscard]] bool restore_member(const PartMap<K, V>& before, const PartMap<K, V>& after, const PartMap<K, V>& current,
                                  PartMap<K, V>& result) {
	bool ok = true;
	auto visit = [&](const K& key) {
		const Shared<V> was = before.version(key);
		const auto take = takes_before(was, after.version(key), current.version(key),
		                               [](const auto& x, const auto& y) { return x == y; });
		ok = ok && take.has_value();
		if (take && *take) {
			result.put(key, was);
		}
	};
	for (const auto& [key, version] : before.versions()) {
		visit(key);
	}
	for (const auto& [key, version] : after.versions()) {
		if (!before.contains(key)) {
			visit(key);
		}
	}
	return ok;
}

/// @return @p list's version of the entry @p key, or none.
template <class V, auto Key, auto Order, class KeyType>
[[nodiscard]] Shared<V> version_in(const PartList<V, Key, Order>& list, const KeyType& key) {
	const std::size_t at = list.index_of(key);
	return at == list.size() ? Shared<V>{} : list.versions()[at];
}

/// @brief Puts @p version (none: drops the entry) in place of @p key's entry in @p out.
template <class V, class KeyOf, class KeyType>
void replace_entry(model_vector<Shared<V>>& out, const KeyType& key, const Shared<V>& version, KeyOf key_of) {
	const auto it = std::ranges::find_if(out, [&](const Shared<V>& e) { return key_of(*e) == key; });
	if (it == out.end()) {
		if (version) {
			out.push_back(version);
		}
	}
	else if (version) {
		*it = version;
	}
	else {
		out.erase(it);
	}
}

/// @brief A list: entry by entry, before's entry (or its absence) where the step changed it, then put in order.
template <class V, auto Key, auto Order>
[[nodiscard]] bool restore_member(const PartList<V, Key, Order>& before, const PartList<V, Key, Order>& after,
                                  const PartList<V, Key, Order>& current, PartList<V, Key, Order>& result) {
	using List = PartList<V, Key, Order>;
	model_vector<Shared<V>> out = current.versions();
	bool ok = true;
	auto visit = [&](const auto& key) {
		const Shared<V> was = version_in(before, key);
		const auto take = takes_before(was, version_in(after, key), version_in(current, key),
		                               [](const auto& x, const auto& y) { return x == y; });
		ok = ok && take.has_value();
		if (take && *take) {
			replace_entry(out, key, was, &List::key_of);
		}
	};
	for (const Shared<V>& entry : before.versions()) {
		visit(List::key_of(*entry));
	}
	for (const Shared<V>& entry : after.versions()) {
		if (before.index_of(List::key_of(*entry)) == before.size()) {
			visit(List::key_of(*entry));
		}
	}
	std::ranges::stable_sort(out, {}, [](const Shared<V>& e) { return List::order_of(*e); });
	result.assign(std::move(out));
	return ok;
}

/// @brief An array: index by index while before, after and current hold as many entries; else as one value, before's
/// where the step changed it.
template <class V>
[[nodiscard]] bool restore_member(const PartArray<V>& before, const PartArray<V>& after, const PartArray<V>& current,
                                  PartArray<V>& result) {
	const auto& b = before.versions();
	const auto& a = after.versions();
	const auto& c = current.versions();
	if (b.size() == a.size() && a.size() == c.size()) {
		auto out = c;
		bool ok = true;
		for (std::size_t i = 0; i < b.size(); ++i) {
			const auto take = takes_before(b[i], a[i], c[i], [](const auto& x, const auto& y) { return x == y; });
			ok = ok && take.has_value();
			if (take && *take) {
				out[i] = b[i];
			}
		}
		result.assign_versions(std::move(out));
		return ok;
	}
	const auto take = takes_before(b, a, c, [](const auto& x, const auto& y) { return std::ranges::equal(x, y); });
	if (take && *take) {
		result.assign_versions(b);
	}
	return take.has_value();
}

/// @return @p map's value for @p key, or none.
template <class Map, class K>
[[nodiscard]] std::optional<typename Map::mapped_type> value_in(const Map& map, const K& key) {
	const auto it = map.find(key);
	return it == map.end() ? std::nullopt : std::optional{it->second};
}

/// @brief A map of plain values: key by key, by value, before's entry (or its absence) where the step changed it.
template <class K, class V, class C, class A>
[[nodiscard]] bool restore_member(const std::map<K, V, C, A>& before, const std::map<K, V, C, A>& after,
                                  const std::map<K, V, C, A>& current, std::map<K, V, C, A>& result) {
	bool ok = true;
	auto visit = [&](const K& key) {
		const std::optional<V> was = value_in(before, key);
		const auto take = takes_before(was, value_in(after, key), value_in(current, key), std::equal_to<>{});
		ok = ok && take.has_value();
		if (take && *take) {
			if (was) {
				result.insert_or_assign(key, *was);
			}
			else {
				result.erase(key);
			}
		}
	};
	for (const auto& [key, value] : before) {
		visit(key);
	}
	for (const auto& [key, value] : after) {
		if (!before.contains(key)) {
			visit(key);
		}
	}
	return ok;
}

/// @return @p list's entry @p key, or none.
template <class V, auto Key, auto Order, class KeyType>
[[nodiscard]] std::optional<V> value_in(const KeyedList<V, Key, Order>& list, const KeyType& key) {
	const V* entry = list.find(key);
	return entry == nullptr ? std::nullopt : std::optional{*entry};
}

/// @brief A keyed list of values: entry by entry, by value, before's entry (or its absence) where the step changed
/// it, then put in order.
template <class V, auto Key, auto Order>
[[nodiscard]] bool restore_member(const KeyedList<V, Key, Order>& before, const KeyedList<V, Key, Order>& after,
                                  const KeyedList<V, Key, Order>& current, KeyedList<V, Key, Order>& result) {
	using List = KeyedList<V, Key, Order>;
	model_vector<V> out = current.entries();
	bool ok = true;
	auto visit = [&](const auto& key) {
		const std::optional<V> was = value_in(before, key);
		const auto take = takes_before(was, value_in(after, key), value_in(current, key), std::equal_to<>{});
		ok = ok && take.has_value();
		if (!take || !*take) {
			return;
		}
		const auto it = std::ranges::find(out, key, Key);
		if (it == out.end()) {
			if (was) {
				out.push_back(*was);
			}
		}
		else if (was) {
			*it = *was;
		}
		else {
			out.erase(it);
		}
	};
	for (const V& entry : before) {
		visit(List::key_of(entry));
	}
	for (const V& entry : after) {
		if (before.find(List::key_of(entry)) == nullptr) {
			visit(List::key_of(entry));
		}
	}
	result.assign(std::move(out));
	return ok;
}

/// @brief A plain field, compared by value: before's value where the step changed it.
template <class M>
[[nodiscard]] bool restore_member(const M& before, const M& after, const M& current, M& result) {
	const auto take = takes_before(before, after, current, std::equal_to<>{});
	if (take && *take) {
		result = before;
	}
	return take.has_value();
}

template <class T>
concept validated = requires(const T& t) {
	{ validate(t) } -> std::convertible_to<bool>;
};

/// @return The heap a payload holds beyond itself, for the payloads parts hold.
template <class P>
[[nodiscard]] std::size_t heap_bytes(const P& payload) {
	if constexpr (requires { payload.heap_bytes(); }) {
		return payload.heap_bytes();
	}
	else if constexpr (std::is_same_v<P, std::string>) {
		return payload.capacity() > sizeof(std::string) ? payload.capacity() : 0;
	}
	else {
		return 0;
	}
}

template <class P>
[[nodiscard]] std::size_t payload_bytes(const P& payload) {
	return sizeof(P) + heap_bytes(payload);
}

template <class M>
[[nodiscard]] std::size_t changed_member_bytes(const M& before, const M& after) {
	if constexpr (is_part<M>::value) {
		return before.version() == after.version() ? 0 : payload_bytes(before.value());
	}
	else if constexpr (is_part_map<M>::value) {
		std::size_t bytes = 0;
		for (const auto& [key, version] : before.versions()) {
			if (after.version(key) != version) {
				bytes += payload_bytes(*version);
			}
		}
		return bytes;
	}
	else if constexpr (is_part_array<M>::value) {
		std::size_t bytes = 0;
		for (std::size_t i = 0; i < before.size(); ++i) {
			if (i >= after.size() || after.versions()[i] != before.versions()[i]) {
				bytes += payload_bytes(before[i]);
			}
		}
		return bytes;
	}
	else if constexpr (is_keyed_list<M>::value) {
		std::size_t bytes = 0;
		for (const auto& entry : before) {
			const auto* now = after.find(M::key_of(entry));
			bytes += now == nullptr || !(*now == entry) ? sizeof(entry) : 0;
		}
		return bytes;
	}
	else if constexpr (is_plain_map<M>::value) {
		std::size_t bytes = 0;
		for (const auto& [key, value] : before) {
			const auto it = after.find(key);
			bytes += it == after.end() || !(it->second == value) ? sizeof(typename M::value_type) : 0;
		}
		return bytes;
	}
	else if constexpr (is_part_list<M>::value) {
		std::size_t bytes = 0;
		for (const auto& version : before.versions()) {
			const std::size_t at = after.index_of(M::key_of(*version));
			if (at == after.size() || after.versions()[at] != version) {
				bytes += payload_bytes(*version);
			}
		}
		return bytes;
	}
	else {
		return 0;
	}
}

template <class... Ms>
[[nodiscard]] consteval std::size_t laid_out_size(std::size_t record_align) {
	std::size_t offset = 0;
	((offset = (offset + alignof(Ms) - 1) / alignof(Ms) * alignof(Ms) + sizeof(Ms)), ...);
	return (offset + record_align - 1) / record_align * record_align;
}

template <class T, class Tuple>
struct cover;
template <class T, class... Ms>
struct cover<T, std::tuple<Ms...>> {
	static constexpr bool value = laid_out_size<std::remove_cvref_t<Ms>...>(alignof(T)) == sizeof(T);
};

} // namespace parts_detail

/// @brief What an undo of a step leaves a record as, part by part. A part (or an entry of a keyed collection, or a
///        plain field) the step changed — @p before is not @p after — takes @p before's version where @p current
///        holds @p after's or @p before's, and clashes otherwise; every other part takes @p current's. A list's
///        result is put back in order. A record with `validate(const T&)` clashes where the result fails it.
/// @return The record, or RestoreClash.
template <class T>
[[nodiscard]] std::expected<T, RestoreClash> restore3(const T& before, const T& after, const T& current) {
	T result = current;
	const bool ok = std::apply(
	    [&](auto&... out) {
		    return std::apply(
		        [&](const auto&... b) {
			        return std::apply(
			            [&](const auto&... a) {
				            return std::apply(
				                [&](const auto&... c) {
					                bool all = true;
					                ((all = parts_detail::restore_member(b, a, c, out) && all), ...);
					                return all;
				                },
				                current.parts());
			            },
			            after.parts());
		        },
		        before.parts());
	    },
	    result.parts());
	if (!ok) {
		return std::unexpected(RestoreClash{});
	}
	if constexpr (parts_detail::validated<T>) {
		if (!validate(result)) {
			return std::unexpected(RestoreClash{});
		}
	}
	return result;
}

/// @return The bytes @p before holds that @p after does not share: the record itself and each part or entry whose
///         version differs (0 when they are the same record).
template <class T>
[[nodiscard]] std::size_t changed_bytes(const T& before, const T& after) {
	if (&before == &after) {
		return 0;
	}
	std::size_t bytes = std::apply(
	    [&](const auto&... b) {
		    return std::apply([&](const auto&... a) { return (parts_detail::changed_member_bytes(b, a) + ... + 0); },
		                      after.parts());
	    },
	    before.parts());
	return bytes == 0 ? 0 : bytes + sizeof(T);
}

/// @return Whether T's parts() names every member: laid out in declaration order, they make up sizeof(T). A member
///         missing from parts() makes the record larger than its parts (unless it fits in padding, which a record
///         with parts and plain fields of one alignment never has).
template <class T>
[[nodiscard]] consteval bool parts_cover() {
	return parts_detail::cover<T, decltype(std::declval<const T&>().parts())>::value;
}

} // namespace deluge::project
