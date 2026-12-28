/// @file
/// @brief The schema's descriptors: how a record's fields are found, written and read.
///
/// A descriptor names its members through small accessor functions over `void*`, so that one copy of the walk serves
/// every record type; the typed builders in fields.h make them, and Schema<R> keeps a record's type beside its
/// descriptor.
export module deluge.serialization.schema:descriptor;

import std.compat;
import deluge.serialization.value;
import :extras;
import :function_ref;
import :reader;
import :report;
import :walk_context;
import :writer;

export namespace deluge::serialization::schema {

struct FieldDesc;
struct RecordDesc;

/// The key that names a record's alternative, written first.
inline constexpr std::string_view kKindKey = "kind";

/// @brief What a scalar field may hold: a range, or, for a choice, the words its values are written as (value i as
/// word i).
struct ScalarRule {
	int64_t min{std::numeric_limits<int64_t>::min()};
	int64_t max{std::numeric_limits<int64_t>::max()};
	std::span<const std::string_view> words;
};

/// @brief How one member type is written and read as a scalar.
struct ScalarCodec {
	std::string_view form; ///< what the schema lock records: `integer`, `bool`, `text` or `real`
	void (*write)(const void* member, const ScalarRule& rule, Writer& out, const WalkContext& context) = nullptr;
	/// Reads the next value into the member; clamps and notes a value outside the rule.
	std::expected<void, LoadError::Kind> (*read)(void* member, const ScalarRule& rule, Reader& in,
	                                             WalkContext& context) = nullptr;
	const void* type{nullptr}; ///< &kTypeTag<T> for the member type T it is made for; null for any
	bool takes_caller{false};  ///< whether it writes and reads through the walk's caller context
};

/// @brief Whether @p codec is made for a member whose type's tag is @p type.
/// @param codec The codec.
/// @param type  &kTypeTag<T> for the member's type T.
/// @return True when it is, or when the codec names no type.
[[nodiscard]] constexpr bool codec_fits(const ScalarCodec& codec, const void* type) {
	return codec.type == nullptr || codec.type == type;
}

/// @brief How a field's member is found from the object its record describes.
struct Access {
	const void* (*get)(const void* owner) = nullptr;
	void* (*get_mut)(void* owner) = nullptr;
};

/// @brief How an optional member is read and changed.
struct OptionalOps {
	bool (*has_value)(const void* member) = nullptr;
	const void* (*value)(const void* member) = nullptr;
	/// Makes the member hold a default value, and returns it.
	void* (*emplace)(void* member) = nullptr;
	void (*reset)(void* member) = nullptr;
};

/// @brief Whether an append made its item.
enum class Appended : uint8_t {
	Yes,         ///< the item was made and filled
	Full,        ///< the list holds no more; fill was not called
	DuplicateId, ///< the item was filled, and its id is already in the list
};

/// @brief How a list member is walked and built.
struct ListOps {
	void (*for_each)(const void* list, FunctionRef<void(const void* element)> visit) = nullptr;
	void (*clear)(void* list) = nullptr;
	/// Makes item @p index, of alternative @p alternative (0 for a list of one kind), and calls fill with it once,
	/// unless the list is full.
	Appended (*append)(void* list, std::size_t index, std::size_t alternative,
	                   FunctionRef<void(void* element)> fill) = nullptr;
	std::size_t capacity{std::numeric_limits<std::size_t>::max()};
};

/// @brief One kind a record of several kinds can be: its word and its fields.
struct Alternative {
	std::string_view word;
	const RecordDesc* record;
};

/// @brief How a member of several kinds is walked: which kind it is, and the object that kind's fields describe.
struct VariantDesc {
	std::span<const Alternative> alternatives;
	std::size_t (*index)(const void* member) = nullptr;
	const void* (*get)(const void* member) = nullptr;
	/// Makes the member alternative @p index with default values, and returns the object its fields describe.
	void* (*emplace)(void* member, std::size_t index) = nullptr;
};

/// @brief A plugin read that put the node's state in its member.
struct PluginDecoded {
	bool operator==(const PluginDecoded&) const = default;
};

/// @brief A plugin read that left its member as it was: no registered plugin reads the node. The walk keeps the node
/// in the owning record's extras, and writes it back while the member holds no state of its own.
struct PluginKept {
	Value node; ///< the node, whole, as the document has it
	/// What the walk notes it as: no registered plugin reads it, or (PluginVersionDiffers) its version is not the one
	/// its plugin writes.
	LoadNote::Kind why = LoadNote::Kind::PluginStateKept;
	bool operator==(const PluginKept&) const = default;
};

/// @brief What a plugin read made of its node. A node it refuses is the read's LoadError instead.
using PluginOutcome = std::variant<PluginDecoded, PluginKept>;

/// @brief What a plugin read through a Value (plugin_ops_of's Value form) made of its node.
/// @note Transitional, removed by C: the param and baseline nodes read through a Value until they read in stream.
enum class PluginRead : uint8_t {
	Decoded, ///< the member holds the node's state
	Keep,    ///< no registered plugin reads it: the node is kept, as PluginKept
	Bad,     ///< the node is not a plugin node: BadPluginState
};

/// @brief How a plugin's state member is written and read, as a node (plugin_node.h).
struct PluginOps {
	std::string_view name; ///< what the schema lock records
	uint32_t version;      ///< the node version it writes
	/// Whether the member holds a state of its own; while it does not, a node kept from the file is written instead.
	bool (*has_state)(const void* member) = nullptr;
	void (*write)(const void* member, Writer& out, const WalkContext& context) = nullptr;
	/// Reads the node @p in is on into the member: consumes it whole, whatever it returns.
	std::expected<PluginOutcome, LoadError> (*read)(void* member, Reader& in, WalkContext& context) = nullptr;
	/// Whether the member can read its node yet: one that is not is read after the owning record's other keys (an
	/// instrument slot's plugin, before the slot's plugin id). Null: always ready.
	bool (*ready)(const void* member) = nullptr;
	bool takes_caller{false}; ///< whether it writes and reads through the walk's caller context
};

struct ScalarShape {
	const ScalarCodec* codec{nullptr};
	ScalarRule rule{};
	const void* type{nullptr}; ///< &kTypeTag<T> for a member of type T
};
struct RecordShape {
	const RecordDesc* record{nullptr};
};
struct OptionalShape {
	const OptionalOps* ops{nullptr};
	const FieldDesc* value{nullptr}; ///< the held value's field, keyless, whose access is the value itself
	/// A value naming, anywhere in it, a kind no alternative has reads as none, noted; else the document is refused.
	bool skips_unknown_kinds{false};
};
struct ListShape {
	const ListOps* ops{nullptr};
	const FieldDesc* element{nullptr}; ///< an item's field, keyless, whose access is the item itself
	std::string_view id_key;           ///< the key of the item field each item's is unique in; empty for none
	/// An item naming, anywhere in it, a kind no alternative has is dropped, noted; else the document is refused.
	bool skips_unknown_kinds{false};
};
struct VariantShape {
	const VariantDesc* variant{nullptr};
};
struct PluginShape {
	const PluginOps* ops{nullptr};
};
using Shape = std::variant<ScalarShape, RecordShape, OptionalShape, ListShape, VariantShape, PluginShape>;

/// @brief One key of a record: where its member is, and its shape.
struct FieldDesc {
	std::string_view key;
	Access access;
	Shape shape;
};

/// @brief One key of a record and the index of its field, so that a key's field is found by binary search.
struct KeyIndex {
	std::string_view key;
	uint16_t field;
};

/// @brief A record's fields, in the order written, its keys sorted, and where it keeps unknown keys.
struct RecordDesc {
	std::string_view name;
	std::span<const FieldDesc> fields;
	std::span<const KeyIndex> by_key; ///< each field's key and index, sorted by key (fields.h builds it)
	/// Its kept unknown keys; null for a closed record, which drops them.
	const Extras* (*extras)(const void* record) = nullptr;
	Extras* (*extras_mut)(void* record) = nullptr;
};

/// @brief The field of @p desc at @p key.
/// @param desc The record.
/// @param key The key.
/// @return The field, a pointer into @p desc's fields; nullptr (the non-owning "absent") when it has none at @p key.
[[nodiscard]] constexpr const FieldDesc* find_field(const RecordDesc& desc, std::string_view key) {
	const auto at = std::ranges::lower_bound(desc.by_key, key, {}, &KeyIndex::key);
	return at != desc.by_key.end() && at->key == key ? &desc.fields[at->field] : nullptr;
}

} // namespace deluge::serialization::schema

namespace deluge::serialization::schema::detail {

/// The deepest nesting needs_caller() looks through: a record type that holds itself is cut off there.
inline constexpr std::size_t kCallerSearchDepth = 32;

constexpr bool needs_caller(const RecordDesc& desc, std::size_t depth);

constexpr bool needs_caller(const FieldDesc& field, std::size_t depth) {
	if (depth == 0) {
		return false;
	}
	if (const auto* scalar = std::get_if<ScalarShape>(&field.shape)) {
		return scalar->codec->takes_caller;
	}
	if (const auto* record = std::get_if<RecordShape>(&field.shape)) {
		return needs_caller(*record->record, depth - 1);
	}
	if (const auto* optional = std::get_if<OptionalShape>(&field.shape)) {
		return needs_caller(*optional->value, depth - 1);
	}
	if (const auto* list = std::get_if<ListShape>(&field.shape)) {
		return needs_caller(*list->element, depth - 1);
	}
	if (const auto* variant = std::get_if<VariantShape>(&field.shape)) {
		return std::ranges::any_of(variant->variant->alternatives, [&](const Alternative& alternative) {
			return needs_caller(*alternative.record, depth - 1);
		});
	}
	const auto* plugin = std::get_if<PluginShape>(&field.shape);
	return plugin != nullptr && plugin->ops->takes_caller;
}

constexpr bool needs_caller(const RecordDesc& desc, std::size_t depth) {
	return std::ranges::any_of(desc.fields, [&](const FieldDesc& field) { return needs_caller(field, depth); });
}

} // namespace deluge::serialization::schema::detail

export namespace deluge::serialization::schema {

/// @brief Whether walking a record of @p desc writes or reads through a caller context: it holds, at any depth, a
/// plugin node or a scalar whose ops take one.
/// @param desc The record.
/// @return True when it does.
[[nodiscard]] constexpr bool needs_caller(const RecordDesc& desc) {
	return detail::needs_caller(desc, detail::kCallerSearchDepth);
}

/// @brief A record type's descriptor, so that the typed entry points take only records it describes.
/// @tparam R The record type.
template <typename R>
struct Schema {
	const RecordDesc* desc;
};

} // namespace deluge::serialization::schema
