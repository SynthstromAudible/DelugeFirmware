#include "serialization/schema/traversal.h"

#include "serialization/schema/descriptor.h"
#include "serialization/schema/extras.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/value_reader.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"
#include "serialization/tree.h"
#include "serialization/value.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace deluge::serialization::schema {
namespace {

template <typename... Fs>
struct Overloaded : Fs... {
	using Fs::operator()...;
};

/// What decoding a value did: read it, or kept a plugin node in the owning record's extras.
enum class Decoded : uint8_t { VALUE, KEPT };
using Result = std::expected<Decoded, LoadError>;

/// Where a plugin node no plugin reads is kept: the record holding the field, and the field's key.
struct Owner {
	Extras* extras{nullptr};
	std::string_view key;
};

void encode_value(const FieldDesc& field, const void* member, Writer& out, const WalkContext& context);

/// Whether @p member holds nothing of its own: a plugin with no state, or an optional with no value. A node kept
/// from the file for such a field is written in its place.
bool holds_nothing(const FieldDesc& field, const void* member) {
	if (const auto* plugin = std::get_if<PluginShape>(&field.shape)) {
		return !plugin->ops->has_state(member);
	}
	if (const auto* optional = std::get_if<OptionalShape>(&field.shape)) {
		return !optional->ops->has_value(member);
	}
	return false;
}

/// Whether the kept entry at @p key stands for one of @p desc's fields, now holding a value of its own.
bool superseded(const RecordDesc& desc, const void* record, std::string_view key) {
	const auto field = std::ranges::find(desc.fields, key, &FieldDesc::key);
	return field != desc.fields.end() && !holds_nothing(*field, field->access.get(record));
}

void encode_fields(const RecordDesc& desc, const void* record, Writer& out, const WalkContext& context) {
	const Extras* extras = desc.extras != nullptr ? desc.extras(record) : nullptr;
	for (const FieldDesc& field : desc.fields) {
		const void* member = field.access.get(record);
		if (extras != nullptr && extras->holds(field.key) && holds_nothing(field, member)) {
			continue; // a plugin node no plugin read, written below as it was read
		}
		out.key(field.key);
		encode_value(field, member, out, context);
	}
	if (extras != nullptr) {
		for (const auto& [key, value] : extras->entries()) {
			if (!superseded(desc, record, key)) {
				out.key(key);
				out.value(value);
			}
		}
	}
}

void encode_variant(const VariantDesc& variant, const void* member, Writer& out, const WalkContext& context) {
	const std::size_t index = variant.index(member);
	if (index >= variant.alternatives.size()) {
		out.null(); // a kind the schema has no word for: reading it back fails at its path
		return;
	}
	const Alternative& alternative = variant.alternatives[index];
	out.begin_record();
	out.key(kKindKey);
	out.text(alternative.word);
	encode_fields(*alternative.record, variant.get(member), out, context);
	out.end_record();
}

void encode_value(const FieldDesc& field, const void* member, Writer& out, const WalkContext& context) {
	std::visit(Overloaded{
	               [&](const ScalarShape& shape) { shape.codec->write(member, shape.rule, out); },
	               [&](const RecordShape& shape) {
		               out.begin_record();
		               encode_fields(*shape.record, member, out, context);
		               out.end_record();
	               },
	               [&](const OptionalShape& shape) {
		               if (shape.ops->has_value(member)) {
			               encode_value(*shape.value, shape.ops->value(member), out, context);
		               }
		               else {
			               out.null();
		               }
	               },
	               [&](const ListShape& shape) {
		               out.begin_list();
		               shape.ops->for_each(member,
		                                   [&](const void* item) { encode_value(*shape.element, item, out, context); });
		               out.end_list();
	               },
	               [&](const VariantShape& shape) { encode_variant(*shape.variant, member, out, context); },
	               [&](const PluginShape& shape) { shape.ops->write(member, out, context); },
	           },
	           field.shape);
}

Result decode_value(const FieldDesc& field, void* member, Reader& in, WalkContext& context, Owner owner);

/// Whether @p field holds a plugin node, alone or as an optional's value: such a field is read after the record's
/// other keys, because a plugin reads its node knowing the record's other fields (an instrument slot's plugin id).
bool is_plugin(const FieldDesc& field) {
	if (std::holds_alternative<PluginShape>(field.shape)) {
		return true;
	}
	const auto* optional = std::get_if<OptionalShape>(&field.shape);
	return optional != nullptr && std::holds_alternative<PluginShape>(optional->value->shape);
}

/// A plugin field's node, held until the record's other keys are read.
struct Deferred {
	const FieldDesc* field;
	Value node;
};

std::expected<void, LoadError> decode_fields(const RecordDesc& desc, void* record, Reader& in, WalkContext& context) {
	Extras* extras = desc.extras_mut != nullptr ? desc.extras_mut(record) : nullptr;
	std::vector<Deferred> deferred;
	while (std::optional<std::string> key = in.next_key()) {
		context.enter(*key);
		const auto field = std::ranges::find(desc.fields, std::string_view{*key}, &FieldDesc::key);
		if (field == desc.fields.end()) {
			if (extras != nullptr) {
				extras->keep(*key, in.value());
				context.note(LoadNote::Kind::UnknownKeyKept);
			}
			else {
				(void)in.value();
				context.note(LoadNote::Kind::UnknownKeyDropped);
			}
		}
		else if (is_plugin(*field)) {
			deferred.push_back({.field = &*field, .node = in.value()});
		}
		else if (Result done = decode_value(*field, field->access.get_mut(record), in, context,
		                                    {.extras = extras, .key = field->key});
		         !done) {
			return std::unexpected(std::move(done.error()));
		}
		context.leave();
	}
	for (const Deferred& plugin : deferred) {
		context.enter(plugin.field->key);
		ValueReader node{plugin.node};
		if (Result done = decode_value(*plugin.field, plugin.field->access.get_mut(record), node, context,
		                               {.extras = extras, .key = plugin.field->key});
		    !done) {
			return std::unexpected(std::move(done.error()));
		}
		context.leave();
	}
	return {};
}

std::expected<void, LoadError> enter_record(Reader& in, WalkContext& context) {
	if (in.peek() != Token::RECORD) {
		(void)in.value();
		return std::unexpected(context.error(LoadError::Kind::WRONG_TYPE));
	}
	in.enter_record();
	return {};
}

/// Enter the record of several kinds @p in is on and read its kind.
std::expected<std::size_t, LoadError> enter_variant(const VariantDesc& variant, Reader& in, WalkContext& context) {
	if (auto entered = enter_record(in, context); !entered) {
		return std::unexpected(std::move(entered.error()));
	}
	const std::optional<std::string> key = in.next_key();
	if (!key || *key != kKindKey) {
		return std::unexpected(context.error(LoadError::Kind::NO_KIND));
	}
	context.enter(kKindKey);
	const std::optional<std::string> word = in.text();
	const auto chosen = word ? std::ranges::find(variant.alternatives, std::string_view{*word}, &Alternative::word)
	                         : variant.alternatives.end();
	if (chosen == variant.alternatives.end()) {
		return std::unexpected(context.error(word ? LoadError::Kind::UNKNOWN_KIND : LoadError::Kind::WRONG_TYPE));
	}
	context.leave();
	return static_cast<std::size_t>(chosen - variant.alternatives.begin());
}

bool names_unknown_kind(const FieldDesc& field, const Value& node);

/// Whether a record @p node, read as @p desc, names a kind no alternative has.
bool record_names_unknown_kind(const RecordDesc& desc, const Value& node) {
	if (!node.isMap()) {
		return false;
	}
	return std::ranges::any_of(desc.fields, [&](const FieldDesc& field) {
		const Value* value = node.find(field.key);
		return value != nullptr && names_unknown_kind(field, *value);
	});
}

/// Whether @p node, read as @p field, names anywhere in it a kind no alternative has. Anything else wrong with it is
/// left to the decode.
bool names_unknown_kind(const FieldDesc& field, const Value& node) {
	return std::visit(
	    Overloaded{
	        [](const ScalarShape& /*shape*/) -> bool { return false; },
	        [](const PluginShape& /*shape*/) -> bool { return false; },
	        [&](const RecordShape& shape) -> bool { return record_names_unknown_kind(*shape.record, node); },
	        [&](const OptionalShape& shape) -> bool { return names_unknown_kind(*shape.value, node); },
	        [&](const ListShape& shape) -> bool {
		        return node.isArray() && std::ranges::any_of(node.items(), [&](const Value& item) {
			               return names_unknown_kind(*shape.element, item);
		               });
	        },
	        [&](const VariantShape& shape) -> bool {
		        const std::string* word = node.isMap() ? text_of(node.find(kKindKey)) : nullptr;
		        if (word == nullptr) {
			        return false;
		        }
		        const auto& alternatives = shape.variant->alternatives;
		        const auto named = std::ranges::find(alternatives, *word, &Alternative::word);
		        return named == alternatives.end() || record_names_unknown_kind(*named->record, node);
	        },
	    },
	    field.shape);
}

/// Skip the rest of a record already entered.
void drain(Reader& in) {
	while (in.next_key()) {
		(void)in.value();
	}
}

std::expected<void, LoadError> decode_item(const ListShape& list, void* member, std::size_t index, Reader& in,
                                           WalkContext& context) {
	const auto* variant = std::get_if<VariantShape>(&list.element->shape);
	std::size_t alternative = 0;
	if (variant != nullptr) {
		auto chosen = enter_variant(*variant->variant, in, context);
		if (!chosen) {
			return std::unexpected(std::move(chosen.error()));
		}
		alternative = *chosen;
	}
	std::expected<void, LoadError> filled{};
	const Appended appended = list.ops->append(member, index, alternative, [&](void* item) {
		if (variant != nullptr) {
			const Alternative& kind = variant->variant->alternatives[alternative];
			filled = decode_fields(*kind.record, variant->variant->emplace(item, alternative), in, context);
		}
		else if (Result done = decode_value(*list.element, item, in, context, {}); !done) {
			filled = std::unexpected(std::move(done.error()));
		}
	});
	if (!filled) {
		return filled;
	}
	switch (appended) {
	case Appended::YES:
		return {};
	case Appended::FULL:
		if (variant != nullptr) {
			drain(in);
		}
		else {
			(void)in.value();
		}
		context.note(LoadNote::Kind::TooManyItems);
		return {};
	case Appended::DUPLICATE_ID:
		return std::unexpected(context.error(LoadError::Kind::DUPLICATE_ID));
	}
	return {};
}

Result decode_list(const ListShape& shape, void* member, Reader& in, WalkContext& context) {
	if (in.peek() != Token::LIST) {
		(void)in.value();
		return std::unexpected(context.error(LoadError::Kind::WRONG_TYPE));
	}
	in.enter_list();
	shape.ops->clear(member);
	std::size_t kept = 0;
	for (std::size_t index = 0; in.next_item(); ++index) {
		context.enter(index);
		std::expected<void, LoadError> done{};
		if (shape.skips_unknown_kinds) {
			const Value node = in.value();
			if (names_unknown_kind(*shape.element, node)) {
				context.note(LoadNote::Kind::UnknownKindDropped);
				context.leave();
				continue;
			}
			ValueReader item{node};
			done = decode_item(shape, member, kept, item, context);
		}
		else {
			done = decode_item(shape, member, kept, in, context);
		}
		if (!done) {
			return std::unexpected(std::move(done.error()));
		}
		++kept;
		context.leave();
	}
	return Decoded::VALUE;
}

Result decode_variant(const VariantShape& shape, void* member, Reader& in, WalkContext& context) {
	auto chosen = enter_variant(*shape.variant, in, context);
	if (!chosen) {
		return std::unexpected(std::move(chosen.error()));
	}
	const Alternative& kind = shape.variant->alternatives[*chosen];
	if (auto done = decode_fields(*kind.record, shape.variant->emplace(member, *chosen), in, context); !done) {
		return std::unexpected(std::move(done.error()));
	}
	return Decoded::VALUE;
}

Result decode_plugin(const PluginShape& shape, void* member, Reader& in, WalkContext& context, Owner owner) {
	Value node = in.value();
	switch (shape.ops->read(member, node, context)) {
	case PluginRead::DECODED:
		return Decoded::VALUE;
	case PluginRead::KEEP:
		if (owner.extras != nullptr) {
			owner.extras->keep(std::string{owner.key}, std::move(node));
			context.note(LoadNote::Kind::PluginStateKept);
		}
		else {
			context.note(LoadNote::Kind::UnknownKeyDropped);
		}
		return Decoded::KEPT;
	case PluginRead::BAD:
		break;
	}
	return std::unexpected(context.error(LoadError::Kind::BAD_PLUGIN_STATE));
}

Result decode_value(const FieldDesc& field, void* member, Reader& in, WalkContext& context, Owner owner) {
	return std::visit(Overloaded{
	                      [&](const ScalarShape& shape) -> Result {
		                      if (auto done = shape.codec->read(member, shape.rule, in, context); !done) {
			                      return std::unexpected(context.error(done.error()));
		                      }
		                      return Decoded::VALUE;
	                      },
	                      [&](const RecordShape& shape) -> Result {
		                      if (auto entered = enter_record(in, context); !entered) {
			                      return std::unexpected(std::move(entered.error()));
		                      }
		                      if (auto done = decode_fields(*shape.record, member, in, context); !done) {
			                      return std::unexpected(std::move(done.error()));
		                      }
		                      return Decoded::VALUE;
	                      },
	                      [&](const OptionalShape& shape) -> Result {
		                      if (in.peek() == Token::NONE) {
			                      (void)in.value();
			                      shape.ops->reset(member);
			                      return Decoded::VALUE;
		                      }
		                      if (shape.skips_unknown_kinds) {
			                      const Value node = in.value();
			                      if (names_unknown_kind(*shape.value, node)) {
				                      shape.ops->reset(member);
				                      context.note(LoadNote::Kind::UnknownKindDropped);
				                      return Decoded::VALUE;
			                      }
			                      ValueReader held{node};
			                      Result done =
			                          decode_value(*shape.value, shape.ops->emplace(member), held, context, owner);
			                      if (done && *done == Decoded::KEPT) {
				                      shape.ops->reset(member);
			                      }
			                      return done;
		                      }
		                      Result done = decode_value(*shape.value, shape.ops->emplace(member), in, context, owner);
		                      if (done && *done == Decoded::KEPT) {
			                      shape.ops->reset(member); // the node is in the owner's extras
		                      }
		                      return done;
	                      },
	                      [&](const ListShape& shape) { return decode_list(shape, member, in, context); },
	                      [&](const VariantShape& shape) { return decode_variant(shape, member, in, context); },
	                      [&](const PluginShape& shape) { return decode_plugin(shape, member, in, context, owner); },
	                  },
	                  field.shape);
}

} // namespace

void encode_record(const RecordDesc& desc, const void* record, Writer& out, const WalkContext& context) {
	out.begin_record();
	encode_fields(desc, record, out, context);
	out.end_record();
}

std::expected<void, LoadError> decode_record(const RecordDesc& desc, void* record, Reader& in, WalkContext& context) {
	if (auto entered = enter_record(in, context); !entered) {
		return entered;
	}
	return decode_fields(desc, record, in, context);
}

} // namespace deluge::serialization::schema
