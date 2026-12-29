#pragma once

/// @file
/// @brief Owner records on versions: a record is a shared immutable payload (shared.h), written through one accessor
///        that copies it only while something else holds it. Record<T> is one such record; RecordStore<Key, T> is a
///        map of them by key, which tells the record's owner when each write ends.

#include "project/containers.h"
#include "project/edit_guard.h"
#include "project/lane_write_scope.h"
#include "project/shared.h"

import std.compat;

/// @brief Marks a write entry that notes into the hook its store has installed: the census build sets it to
///        [[deprecated]] to find each caller left.
#ifndef DELUGE_UNNOTED_ENTRY
#define DELUGE_UNNOTED_ENTRY
#endif

namespace deluge::project {

/// @brief Count a write made outside any lane-write scope, for a record guarded by @p kKind. The param stores
/// (ModelEdit::ParamStore) stay out of the count until each of their lifetime writes runs under a scope of its own.
template <ModelEdit kKind>
void note_scoped_write() noexcept {
	if constexpr (kKind != ModelEdit::ParamStore) {
		note_record_write();
	}
}

/// @brief A write of one record, in progress. Read and write the payload through it; when it goes, the record's owner
/// is told (RecordStore::on_written). A reference taken through it is the record's until the next write of that
/// record, which may copy the payload: read the record again after it.
template <class T>
class RecordWriter {
public:
	/// @brief What runs when the write ends: the store's callback, with the record's key.
	using Done = void (*)(const void* key, void* context) noexcept;

	RecordWriter(T& payload, Done done, const void* key, void* context) noexcept
	    : payload_{&payload}, done_{done}, key_{key}, context_{context} {}
	RecordWriter(RecordWriter&& other) noexcept
	    : payload_{other.payload_}, done_{std::exchange(other.done_, nullptr)}, key_{other.key_},
	      context_{other.context_} {}
	RecordWriter(const RecordWriter&) = delete;
	RecordWriter& operator=(const RecordWriter&) = delete;
	RecordWriter& operator=(RecordWriter&&) = delete;
	~RecordWriter() {
		if (done_ != nullptr) {
			done_(key_, context_);
		}
	}

	[[nodiscard]] T& operator*() const { return *payload_; }
	[[nodiscard]] T* operator->() const { return payload_; }

private:
	T* payload_;
	Done done_;
	const void* key_;
	void* context_;
};

/// @brief One owner record: a version of T, or none. A copy shares the version; a write copies it first while
/// anything else holds it. Every write and restore is noted for the write audit (lane_write_scope.h), and a version
/// swap is a guarded edit (edit_guard.h) of kind @p kSwap: the render's own kind for a record it reads in place, a
/// kind that leaves it running for one it reads only as published.
template <class T, ModelEdit kSwap = ModelEdit::Nodes>
class Record {
public:
	Record() = default;
	explicit Record(Shared<T> version) noexcept : version_{std::move(version)} {}

	/// @return The payload, to read, or nullptr when the record holds none. Valid until the record's next write.
	[[nodiscard]] const T* get() const { return version_.get(); }
	/// @return The record's version, shared.
	[[nodiscard]] Shared<T> version() const { return version_; }
	/// @return Whether something else holds the record's version, so that a write copies it.
	[[nodiscard]] bool held() const { return version_ && !version_.unique(); }

	/// @brief The payload, to write: a default one when the record holds none, a copy while anything else holds it.
	/// @throws The model's out-of-memory exception when the payload cannot be made; the record is then unchanged.
	[[nodiscard]] RecordWriter<T> write() { return RecordWriter<T>{own().first, nullptr, nullptr, nullptr}; }

	/// @brief The record holds @p version (none when empty). The version let go of is freed here when nothing else
	/// holds it.
	void restore(Shared<T> version) {
		{
			const EditGuard guard{kSwap};
			version_.swap(version);
			version = Shared<T>{};
		}
		note_scoped_write<kSwap>();
	}

private:
	template <class Key, class U, ModelEdit, ModelEdit>
	friend class RecordStore;

	/// @return The payload, to write, and whether it was made or copied (so it is at another address).
	[[nodiscard]] std::pair<T&, bool> own() {
		const bool moves = !version_ || !version_.unique();
		if (moves) {
			Shared<T> fresh = version_ ? Shared<T>::make(*version_) : Shared<T>::make();
			const EditGuard guard{kSwap};
			version_.swap(fresh);
		}
		note_scoped_write<kSwap>();
		return {version_.mutate(), moves};
	}

	Shared<T> version_;
};

/// @brief A hook its owner's copy or move does not carry: the copy starts with none, an assignment keeps the
/// target's.
template <class Hook>
struct OwnHook {
	Hook hook{};
	OwnHook() = default;
	OwnHook(const OwnHook& /*other*/) noexcept {}
	OwnHook& operator=(const OwnHook& /*other*/) noexcept { return *this; }
	OwnHook(OwnHook&& /*other*/) noexcept {}
	OwnHook& operator=(OwnHook&& /*other*/) noexcept { return *this; }
	~OwnHook() = default;
};

/// @brief A song's one record of a kind (the master chain, the mapping table): a Record whose writes and restores a
/// capture frame (version_capture.h) is told of first, with the version it holds, as a RecordStore's are. Its key is
/// std::monostate: there is one.
template <class T>
class NotedRecord {
public:
	/// @brief What runs before the record is written or restored, with the version it holds.
	struct Noted {
		void (*note)(const std::monostate& key, const Shared<T>& before, void* context){nullptr};
		void* context{nullptr};
	};

	NotedRecord() = default;
	explicit NotedRecord(Shared<T> version) noexcept : record_{std::move(version)} {}

	/// @return The payload, to read, or nullptr when the record holds none. Valid until the record's next write.
	[[nodiscard]] const T* get() const { return record_.get(); }
	/// @return The record's version, shared.
	[[nodiscard]] Shared<T> version() const { return record_.version(); }
	/// @return Whether something else holds the record's version, so that a write copies it.
	[[nodiscard]] bool held() const { return record_.held(); }

	/// @brief The payload, to write (Record::write).
	DELUGE_UNNOTED_ENTRY [[nodiscard]] RecordWriter<T> write() { return write(noted_.hook); }
	/// @brief The payload, to write (Record::write), its version noted first by @p by.
	[[nodiscard]] RecordWriter<T> write(const Noted& by) {
		note(by);
		return record_.write();
	}
	/// @brief The record holds @p version (Record::restore).
	DELUGE_UNNOTED_ENTRY void restore(Shared<T> version) { restore(std::move(version), noted_.hook); }
	/// @brief The record holds @p version (Record::restore), the version it held noted first by @p by.
	void restore(Shared<T> version, const Noted& by) {
		note(by);
		record_.restore(std::move(version));
	}

	/// @brief @p noted runs before each write and restore. A copy of the record carries none.
	/// @return The hook it replaces.
	Noted on_noted(Noted noted) noexcept { return std::exchange(noted_.hook, noted); }
	/// @return The hook on_noted() installed.
	DELUGE_UNNOTED_ENTRY [[nodiscard]] const Noted& installed() const noexcept { return noted_.hook; }

private:
	void note(const Noted& by) const {
		if (by.note != nullptr) {
			by.note(std::monostate{}, record_.version(), by.context);
		}
		else {
			note_unheld_record_edit();
		}
	}

	Record<T> record_;
	OwnHook<Noted> noted_;
};

/// @brief Owner records by key. A copy shares every record (a trial copy costs counts, not payloads); a copy or a
/// move tells no owner of its writes until on_written() names one. Its map's edits are guarded as @p kMap, its records'
/// version swaps as @p kSwap (Record).
template <class Key, class T, ModelEdit kMap = ModelEdit::Records, ModelEdit kSwap = ModelEdit::Nodes>
class RecordStore {
	using Map = model_map<Key, Record<T, kSwap>>;

public:
	/// @brief What the owner runs when a write of its record ends, or the record is restored or erased.
	using Written = void (*)(const Key& key, void* context);
	/// @brief What runs before a record is written, restored or erased, with the version it holds (none for a record
	/// not yet made): a capture frame (version_capture.h) keeps it, so the write's copy leaves it as it was.
	struct Noted {
		void (*note)(const Key& key, const Shared<T>& before, void* context){nullptr};
		void* context{nullptr};
	};

	RecordStore() = default;
	RecordStore(const RecordStore& other) : records_{other.records_} {}
	RecordStore& operator=(const RecordStore& other) {
		if (this != &other) {
			const EditGuard guard{kMap};
			records_ = other.records_;
			renew();
		}
		return *this;
	}
	RecordStore(RecordStore&& other) noexcept : records_{std::move(other.records_)} { other.renew(); }
	RecordStore& operator=(RecordStore&& other) noexcept {
		if (this != &other) {
			const EditGuard guard{kMap};
			records_ = std::move(other.records_);
			renew();
			other.renew();
		}
		return *this;
	}
	~RecordStore() = default;

	/// @return @p key's record, to read, or nullptr. Valid until that record's next write.
	[[nodiscard]] const T* find(const Key& key) const {
		const auto it = records_.find(key);
		return it == records_.end() ? nullptr : it->second.get();
	}
	/// @return Whether @p key has a record.
	[[nodiscard]] bool contains(const Key& key) const { return find(key) != nullptr; }
	/// @return @p key's version, shared, or none.
	[[nodiscard]] Shared<T> version(const Key& key) const {
		const auto it = records_.find(key);
		return it == records_.end() ? Shared<T>{} : it->second.version();
	}
	/// @return Whether something besides the store holds @p key's version: a write would copy it first.
	[[nodiscard]] bool held(const Key& key) const {
		const auto it = records_.find(key);
		return it != records_.end() && it->second.held();
	}
	/// @return How many records the store holds.
	[[nodiscard]] std::size_t size() const { return records_.size(); }
	/// @return The stamp of the store's last change that may have moved a payload: a record made, erased or restored,
	///         or a held one copied by a write. A pointer read from the store stays good while the stamp holds; a
	///         write to a payload nothing else holds keeps it.
	[[nodiscard]] uint32_t stamp() const noexcept { return stamp_; }

	/// @brief @p key's record, to write: made empty when absent, copied while anything else holds it.
	/// @throws The model's out-of-memory exception when the record cannot be made; the store is then unchanged.
	DELUGE_UNNOTED_ENTRY [[nodiscard]] RecordWriter<T> write(const Key& key) { return write(key, noted_.hook); }
	/// @brief @p key's record, to write (write(key)), its version noted first by @p by.
	[[nodiscard]] RecordWriter<T> write(const Key& key, const Noted& by) {
		auto it = records_.find(key);
		const bool made = it == records_.end();
		if (made) {
			const EditGuard guard{kMap};
			it = records_.try_emplace(key).first;
		}
		try {
			note(it->first, it->second.version(), by);
			auto [payload, moved] = it->second.own();
			if (moved) {
				renew();
			}
			return RecordWriter<T>{payload, written_ != nullptr ? &RecordStore::done : nullptr, &it->first, this};
		} catch (...) {
			if (made) {
				const EditGuard guard{kMap};
				records_.erase(it);
			}
			throw;
		}
	}

	/// @brief @p key's record, to write, copied first while anything else holds it; nullptr when the store has none
	/// (it makes none).
	/// @throws The model's out-of-memory exception when the record cannot be copied; the store is then unchanged.
	DELUGE_UNNOTED_ENTRY [[nodiscard]] T* writable(const Key& key) { return writable(key, noted_.hook); }
	/// @brief @p key's record, to write (writable(key)), its version noted first by @p by.
	[[nodiscard]] T* writable(const Key& key, const Noted& by) {
		const auto it = records_.find(key);
		if (it == records_.end()) {
			return nullptr;
		}
		note(it->first, it->second.version(), by);
		auto [payload, moved] = it->second.own();
		if (moved) {
			renew();
		}
		return &payload;
	}

	/// @brief @p key's record holds @p version; an empty version erases the record.
	DELUGE_UNNOTED_ENTRY void restore(const Key& key, Shared<T> version) {
		restore(key, std::move(version), noted_.hook);
	}
	/// @brief @p key's record holds @p version (restore(key, version)), the version it held noted first by @p by.
	void restore(const Key& key, Shared<T> version, const Noted& by) {
		if (!version) {
			erase(key, by);
			return;
		}
		auto it = records_.find(key);
		note(key, it == records_.end() ? Shared<T>{} : it->second.version(), by);
		if (it == records_.end()) {
			const EditGuard guard{kMap};
			it = records_.try_emplace(key).first;
		}
		it->second.restore(std::move(version));
		renew();
		tell(it->first);
	}

	/// @brief Drop @p key's record; its version is freed when nothing else holds it.
	DELUGE_UNNOTED_ENTRY void erase(const Key& key) { erase(key, noted_.hook); }
	/// @brief Drop @p key's record (erase(key)), the version it held noted first by @p by.
	void erase(const Key& key, const Noted& by) {
		const auto it = records_.find(key);
		if (it == records_.end()) {
			return;
		}
		const Key erased = it->first;
		note(erased, it->second.version(), by);
		{
			const EditGuard guard{kMap};
			records_.erase(it);
		}
		renew();
		note_scoped_write<kMap>();
		tell(erased);
	}

	/// @brief The owner's callback for each write, restore and erase, with @p context. Null tells no one.
	void on_written(Written written, void* context) noexcept {
		written_ = written;
		context_ = context;
	}

	/// @brief @p noted runs before each write, restore and erase.
	/// @return The hook it replaces.
	Noted on_noted(Noted noted) noexcept { return std::exchange(noted_.hook, noted); }
	/// @return The hook on_noted() installed.
	DELUGE_UNNOTED_ENTRY [[nodiscard]] const Noted& installed() const noexcept { return noted_.hook; }

	/// @brief Reads the records in key order as (key, payload) pairs.
	class Iterator {
	public:
		using iterator_category = std::forward_iterator_tag;
		using value_type = std::pair<const Key&, const T&>;
		using difference_type = std::ptrdiff_t;

		Iterator() = default;
		explicit Iterator(Map::const_iterator it) : it_{it} {}
		[[nodiscard]] value_type operator*() const { return {it_->first, *it_->second.get()}; }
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
	[[nodiscard]] Iterator begin() const { return Iterator{records_.begin()}; }
	[[nodiscard]] Iterator end() const { return Iterator{records_.end()}; }

private:
	static void done(const void* key, void* store) noexcept {
		static_cast<RecordStore*>(store)->tell(*static_cast<const Key*>(key));
	}
	/// @brief Runs @p by with @p key's @p before; with none, the write is one no step holds (note_unheld_record_edit).
	static void note(const Key& key, const Shared<T>& before, const Noted& by) {
		if (by.note != nullptr) {
			by.note(key, before, by.context);
		}
		else {
			note_unheld_record_edit();
		}
	}
	void renew() noexcept { stamp_ = detail::next_map_stamp(); }
	void tell(const Key& key) const {
		if (written_ != nullptr) {
			written_(key, context_);
		}
	}

	Map records_;
	uint32_t stamp_{detail::next_map_stamp()};
	OwnHook<Noted> noted_;
	Written written_{nullptr};
	void* context_{nullptr};
};

} // namespace deluge::project
