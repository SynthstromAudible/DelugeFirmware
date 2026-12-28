/// @file
/// @brief The typed builders that make descriptors: a field from a member pointer or a projection, a record from its
/// fields.
///
/// A projection is a captureless lambda taking the described object by reference (const or not, so write it with
/// `auto&`) and returning its member by reference: `[](auto& view) -> auto& { return view.entry->id; }`.
export module deluge.serialization.schema:fields;

import std.compat;
import :containers;
import :descriptor;
import :extras;
import :scalars;

namespace deluge::serialization::schema::detail {

template <auto Member>
struct MemberOf;
template <typename R, typename T, T R::* Member>
struct MemberOf<Member> {
	using Record = R;
	using Type = T;
};

template <typename View, auto Project>
using Projected = std::remove_cvref_t<decltype(Project(std::declval<View&>()))>;

/// Never defined: calling it while compiling a descriptor is the error.
void a_codec_is_made_for_its_member_type();

/// @brief A scalar shape of a member of type @p T with @p codec, refused while compiling when the codec is made for
/// another type.
template <typename T>
[[nodiscard]] constexpr ScalarShape scalar_shape(const ScalarCodec& codec, ScalarRule rule) {
	if (!codec_fits(codec, &kTypeTag<T>)) {
		a_codec_is_made_for_its_member_type(); // not constexpr: a compile error
	}
	return {.codec = &codec, .rule = rule, .type = &kTypeTag<T>};
}

} // namespace deluge::serialization::schema::detail

export namespace deluge::serialization::schema {

/// The type of the member @p Member points to.
template <auto Member>
using MemberType = detail::MemberOf<Member>::Type;

/// @brief The access of a member, from a pointer to it.
template <auto Member>
inline constexpr Access kMemberAccess{
    .get = [](const void* owner) -> const void* {
	    return &(static_cast<const detail::MemberOf<Member>::Record*>(owner)->*Member);
    },
    .get_mut = [](void* owner) -> void* { return &(static_cast<detail::MemberOf<Member>::Record*>(owner)->*Member); }};

/// @brief The access of a member a projection names, from a view of type @p View (or @p ConstView when only read).
template <typename ConstView, typename View, auto Project>
inline constexpr Access kProjectedAccess{
    .get = [](const void* owner) -> const void* {
	    return std::addressof(Project(*static_cast<const ConstView*>(owner)));
    },
    .get_mut = [](void* owner) -> void* { return std::addressof(Project(*static_cast<View*>(owner))); }};

/// @brief The access of a member a projection names, on a record of type @p R.
template <typename R, auto Project>
inline constexpr Access kProjected = kProjectedAccess<R, R, Project>;

/// @brief The access of the object itself: a list item's or an optional's value field.
inline constexpr Access kSelf{.get = [](const void* owner) { return owner; },
                              .get_mut = [](void* owner) { return owner; }};

/// @brief A scalar field.
/// @tparam Member A pointer to the record's member.
/// @param key  The field's key.
/// @param rule Its range or words; narrowed to what the member's type holds.
/// @return The field.
template <auto Member>
[[nodiscard]] constexpr FieldDesc scalar(std::string_view key, ScalarRule rule = {}) {
	using T = MemberType<Member>;
	return {.key = key,
	        .access = kMemberAccess<Member>,
	        .shape = ScalarShape{.codec = &kScalar<T>, .rule = narrowed<T>(rule), .type = &kTypeTag<T>}};
}

/// @brief A scalar field a projection names.
/// @tparam ConstView The object the field is read from.
/// @tparam View The object the field is written into.
/// @tparam Project The projection naming the member (see this file's note).
/// @param key The field's key.
/// @param rule Its range or words; narrowed to what the member's type holds.
/// @return The field.
template <typename ConstView, typename View, auto Project>
[[nodiscard]] constexpr FieldDesc scalar_at(std::string_view key, ScalarRule rule = {}) {
	using T = detail::Projected<View, Project>;
	return {.key = key,
	        .access = kProjectedAccess<ConstView, View, Project>,
	        .shape = ScalarShape{.codec = &kScalar<T>, .rule = narrowed<T>(rule), .type = &kTypeTag<T>}};
}

/// @brief A scalar field with its own codec (a member type the built-in codecs do not cover).
/// @tparam Member A pointer to the record's member.
/// @param key The field's key.
/// @param codec How the member is written and read.
/// @param rule Its range or words; narrowed to what the member's type holds.
/// @return The field.
template <auto Member>
[[nodiscard]] constexpr FieldDesc scalar_with(std::string_view key, const ScalarCodec& codec, ScalarRule rule) {
	return {
	    .key = key, .access = kMemberAccess<Member>, .shape = detail::scalar_shape<MemberType<Member>>(codec, rule)};
}

/// @brief A scalar field a projection names, with its own codec.
/// @tparam ConstView The object the field is read from.
/// @tparam View The object the field is written into.
/// @tparam Project The projection naming the member (see this file's note).
/// @param key The field's key.
/// @param codec How the member is written and read.
/// @param rule Its range or words; narrowed to what the member's type holds.
/// @return The field.
template <typename ConstView, typename View, auto Project>
[[nodiscard]] constexpr FieldDesc scalar_with_at(std::string_view key, const ScalarCodec& codec, ScalarRule rule) {
	return {.key = key,
	        .access = kProjectedAccess<ConstView, View, Project>,
	        .shape = detail::scalar_shape<detail::Projected<View, Project>>(codec, rule)};
}

/// @brief A nested record field.
/// @tparam Member A pointer to the record's member.
/// @param key The field's key.
/// @param desc The nested record's descriptor.
/// @return The field.
template <auto Member>
[[nodiscard]] constexpr FieldDesc record(std::string_view key, const RecordDesc& desc) {
	return {.key = key, .access = kMemberAccess<Member>, .shape = RecordShape{.record = &desc}};
}

/// @brief A nested record field a projection names.
/// @tparam ConstView The object the field is read from.
/// @tparam View The object the field is written into.
/// @tparam Project The projection naming the member (see this file's note).
/// @param key The field's key.
/// @param desc The nested record's descriptor.
/// @return The field.
template <typename ConstView, typename View, auto Project>
[[nodiscard]] constexpr FieldDesc record_at(std::string_view key, const RecordDesc& desc) {
	return {.key = key, .access = kProjectedAccess<ConstView, View, Project>, .shape = RecordShape{.record = &desc}};
}

/// @brief An optional field: @p value describes the held value (a value_… field).
/// @tparam Member A pointer to the record's member.
/// @param key The field's key.
/// @param value Describes the held value (a value_… field).
/// @return The field.
template <auto Member>
[[nodiscard]] constexpr FieldDesc optional(std::string_view key, const FieldDesc& value) {
	return {.key = key,
	        .access = kMemberAccess<Member>,
	        .shape = OptionalShape{.ops = kOptional<MemberType<Member>>, .value = &value}};
}

/// @brief An optional field a projection names.
/// @tparam ConstView The object the field is read from.
/// @tparam View The object the field is written into.
/// @tparam Project The projection naming the member (see this file's note).
/// @param key The field's key.
/// @param value Describes the held value (a value_… field).
/// @return The field.
template <typename ConstView, typename View, auto Project>
[[nodiscard]] constexpr FieldDesc optional_at(std::string_view key, const FieldDesc& value) {
	return {.key = key,
	        .access = kProjectedAccess<ConstView, View, Project>,
	        .shape = OptionalShape{.ops = kOptional<detail::Projected<View, Project>>, .value = &value}};
}

/// @brief A list field over a standard container.
/// @tparam Member A pointer to the record's member.
/// @param element Describes an item (a value_… field).
/// @param id_key  The key of the item field that is unique across the list; empty for none.
/// @param key The field's key.
/// @return The field.
template <auto Member>
[[nodiscard]] constexpr FieldDesc list(std::string_view key, const FieldDesc& element, std::string_view id_key = {}) {
	return {.key = key,
	        .access = kMemberAccess<Member>,
	        .shape = ListShape{.ops = kList<MemberType<Member>>, .element = &element, .id_key = id_key}};
}

/// @brief A list field with its own ops: a list built over something other than one container.
/// @param key The field's key.
/// @param access Where its member is found.
/// @param ops How the list is walked and built.
/// @param element Describes an item (a value_… field).
/// @param id_key The key of the item field that is unique across the list; empty for none.
/// @return The field.
[[nodiscard]] constexpr FieldDesc list_with(std::string_view key, Access access, const ListOps& ops,
                                            const FieldDesc& element, std::string_view id_key = {}) {
	return {.key = key, .access = access, .shape = ListShape{.ops = &ops, .element = &element, .id_key = id_key}};
}

} // namespace deluge::serialization::schema

namespace deluge::serialization::schema::detail {
/// Never defined: calling it while compiling a descriptor is the error.
void skipping_unknown_kinds_takes_a_list_or_an_optional();
} // namespace deluge::serialization::schema::detail

export namespace deluge::serialization::schema {

/// @brief @p field, a list or an optional, made to drop an item (or read a value as none) that names a kind no
///        alternative has anywhere in it, with a note, where the document would otherwise be refused: what an older
///        firmware does with an entry a newer one wrote of a kind it added.
/// @param field A list or optional field.
/// @return The field.
[[nodiscard]] consteval FieldDesc skipping_unknown_kinds(FieldDesc field) {
	if (auto* list = std::get_if<ListShape>(&field.shape)) {
		list->skips_unknown_kinds = true;
	}
	else if (auto* optional = std::get_if<OptionalShape>(&field.shape)) {
		optional->skips_unknown_kinds = true;
	}
	else {
		detail::skipping_unknown_kinds_takes_a_list_or_an_optional(); // not constexpr: a compile error
	}
	return field;
}

/// @brief A field of several kinds.
/// @tparam Member A pointer to the record's member.
/// @param key The field's key.
/// @param desc The kinds it can be.
/// @return The field.
template <auto Member>
[[nodiscard]] constexpr FieldDesc variant(std::string_view key, const VariantDesc& desc) {
	return {.key = key, .access = kMemberAccess<Member>, .shape = VariantShape{.variant = &desc}};
}

/// @brief A plugin node field.
/// @tparam Member A pointer to the record's member.
/// @param key The field's key.
/// @param ops How the plugin's node is written and read.
/// @return The field.
template <auto Member>
[[nodiscard]] constexpr FieldDesc plugin(std::string_view key, const PluginOps& ops) {
	return {.key = key, .access = kMemberAccess<Member>, .shape = PluginShape{.ops = &ops}};
}

/// @brief A plugin node field whose state is found through @p access.
/// @param key The field's key.
/// @param access Where its member is found.
/// @param ops How the plugin's node is written and read.
/// @return The field.
[[nodiscard]] constexpr FieldDesc plugin_with(std::string_view key, Access access, const PluginOps& ops) {
	return {.key = key, .access = access, .shape = PluginShape{.ops = &ops}};
}

/// @brief A list item or optional value that is a scalar of type @p T.
/// @tparam T The value's type.
/// @param rule Its range or words; narrowed to what the member's type holds.
/// @return The field.
template <typename T>
[[nodiscard]] constexpr FieldDesc value_scalar(ScalarRule rule = {}) {
	return {.key = {},
	        .access = kSelf,
	        .shape = ScalarShape{.codec = &kScalar<T>, .rule = narrowed<T>(rule), .type = &kTypeTag<T>}};
}

/// @brief A list item or optional value that is a scalar of type @p T with its own codec.
/// @tparam T The value's type.
/// @param codec How the value is written and read.
/// @param rule  Its range or words.
/// @return The field.
template <typename T>
[[nodiscard]] constexpr FieldDesc value_with(const ScalarCodec& codec, ScalarRule rule) {
	return {.key = {}, .access = kSelf, .shape = detail::scalar_shape<T>(codec, rule)};
}

/// @brief A list item or optional value that is a record.
/// @param desc The nested record's descriptor.
/// @return The field.
[[nodiscard]] constexpr FieldDesc value_record(const RecordDesc& desc) {
	return {.key = {}, .access = kSelf, .shape = RecordShape{.record = &desc}};
}

/// @brief A list item or optional value of several kinds.
/// @param desc The kinds it can be.
/// @return The field.
[[nodiscard]] constexpr FieldDesc value_variant(const VariantDesc& desc) {
	return {.key = {}, .access = kSelf, .shape = VariantShape{.variant = &desc}};
}

/// @brief A list item or optional value that is a plugin node.
/// @param ops How the plugin's node is written and read.
/// @return The field.
[[nodiscard]] constexpr FieldDesc value_plugin(const PluginOps& ops) {
	return {.key = {}, .access = kSelf, .shape = PluginShape{.ops = &ops}};
}

} // namespace deluge::serialization::schema

namespace deluge::serialization::schema::detail {

/// Never defined: calling it while compiling a descriptor is the error.
void a_record_holds_one_field_per_key();

/// @brief The keys of @p Fields with their indices, sorted by key.
template <const auto& Fields>
[[nodiscard]] consteval auto key_index() {
	static_assert(std::size(Fields) <= std::numeric_limits<uint16_t>::max(), "a record's fields fit a KeyIndex");
	std::array<KeyIndex, std::size(Fields)> index{};
	for (std::size_t i = 0; i < index.size(); ++i) {
		index[i] = {.key = Fields[i].key, .field = static_cast<uint16_t>(i)};
	}
	std::ranges::sort(index, {}, &KeyIndex::key);
	if (std::ranges::adjacent_find(index, {}, &KeyIndex::key) != index.end()) {
		a_record_holds_one_field_per_key(); // not constexpr: a compile error
	}
	return index;
}

/// @brief The key index of @p Fields, in static storage for a descriptor's span.
template <const auto& Fields>
inline constexpr auto kKeyIndex = key_index<Fields>();

} // namespace deluge::serialization::schema::detail

export namespace deluge::serialization::schema {

/// @brief A record that keeps unknown keys in its member @p ExtrasMember.
/// @tparam ExtrasMember A pointer to the record's Extras member.
/// @tparam Fields Its fields, in the order written.
/// @param name The record's name, as the schema lock records it.
/// @return The record's descriptor.
template <auto ExtrasMember, const auto& Fields>
[[nodiscard]] constexpr RecordDesc open_record(std::string_view name) {
	return {.name = name,
	        .fields = Fields,
	        .by_key = detail::kKeyIndex<Fields>,
	        .extras = [](const void* record) -> const Extras* {
		        return static_cast<const Extras*>(kMemberAccess<ExtrasMember>.get(record));
	        },
	        .extras_mut = [](void* record) -> Extras* {
		        return static_cast<Extras*>(kMemberAccess<ExtrasMember>.get_mut(record));
	        }};
}

/// @brief A record over a view that keeps unknown keys in the Extras a projection names.
/// @tparam ConstView The object the field is read from.
/// @tparam View The object the field is written into.
/// @tparam Project The projection naming the member (see this file's note).
/// @tparam Fields Its fields, in the order written.
/// @param name The record's name, as the schema lock records it.
/// @return The record's descriptor.
template <typename ConstView, typename View, auto Project, const auto& Fields>
[[nodiscard]] constexpr RecordDesc open_record_at(std::string_view name) {
	return {.name = name,
	        .fields = Fields,
	        .by_key = detail::kKeyIndex<Fields>,
	        .extras = [](const void* record) -> const Extras* {
		        return static_cast<const Extras*>(kProjectedAccess<ConstView, View, Project>.get(record));
	        },
	        .extras_mut = [](void* record) -> Extras* {
		        return static_cast<Extras*>(kProjectedAccess<ConstView, View, Project>.get_mut(record));
	        }};
}

/// @brief A record that drops unknown keys (an address or identity type).
/// @tparam Fields Its fields, in the order written.
/// @param name The record's name, as the schema lock records it.
/// @return The record's descriptor.
template <const auto& Fields>
[[nodiscard]] constexpr RecordDesc closed_record(std::string_view name) {
	return {
	    .name = name, .fields = Fields, .by_key = detail::kKeyIndex<Fields>, .extras = nullptr, .extras_mut = nullptr};
}

/// @brief The fields of @p parts, one after another.
/// @tparam N The parts' sizes.
/// @param std::array<FieldDesc See the brief.
/// @param parts The arrays to join.
/// @return The joined fields.
template <std::size_t... N>
[[nodiscard]] consteval std::array<FieldDesc, (N + ...)> join(const std::array<FieldDesc, N>&... parts) {
	std::array<FieldDesc, (N + ...)> joined{};
	std::size_t at = 0;
	((std::ranges::copy(parts, joined.begin() + at), at += N), ...);
	return joined;
}

/// @brief Whether no two of @p fields share a key.
/// @param fields Its fields, in the order written.
/// @return True when every key is distinct.
[[nodiscard]] consteval bool keys_unique(std::span<const FieldDesc> fields) {
	for (std::size_t i = 0; i < fields.size(); ++i) {
		for (std::size_t j = i + 1; j < fields.size(); ++j) {
			if (fields[i].key == fields[j].key) {
				return false;
			}
		}
	}
	return true;
}

} // namespace deluge::serialization::schema
