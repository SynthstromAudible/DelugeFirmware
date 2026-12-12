#pragma once

#include "storage/storage_manager.h"
#include <charconv>
#include <cstring>

// Fixed and sparse parameter tables share the same XML/JSON object protocol.
// The callback validates the ID against its collection before storing a value. A value which is an object or array, as
// a later format might write, is skipped whole rather than read as a number, which would leave the reader inside it.
template <typename Store>
void readParameterObject(Deserializer& reader, const char* tag, Store store) {
	reader.match('{');
	const char* name = nullptr;
	while (*(name = reader.readNextTagOrAttributeName()) != 0) {
		uint32_t id = 0;
		if (name[0] == 'p' && name[1] != 0) {
			const char* end = name + std::strlen(name);
			auto result = std::from_chars(name + 1, end, id);
			if (result.ec == std::errc{} && result.ptr == end && !reader.valueIsNested()) {
				store(id, reader);
			}
		}
		reader.exitTag(name);
	}
	reader.exitTag(tag, true);
}

// A table of integer values. accept says whether an ID is one to store, before its value is read: a value of an
// unknown ID, or one which isn't an integer, e.g. a later format's string or a boolean, is left for exitTag() to skip
// whole, so the parameters and fields after it are still read.
template <typename Accept, typename Store>
void readParameterValueObject(Deserializer& reader, const char* tag, Accept accept, Store store) {
	readParameterObject(reader, tag, [&](uint32_t id, Deserializer& value) {
		if (accept(id) && value.valueIsInteger()) {
			store(id, value.readTagOrAttributeValueInt());
		}
	});
}

template <typename Store>
void readParameterValueObject(Deserializer& reader, const char* tag, Store store) {
	readParameterValueObject(reader, tag, [](uint32_t /*id*/) { return true; }, store);
}

// A table of parameters keyed by name. The callback gets each name, which it must use before reading the value. It
// reads the value only for a name it knows and a value of the type it reads (Deserializer::valueIsInteger(),
// valueIsString()): one it leaves is skipped whole, as a nested one is.
template <typename Store>
void readNamedParameterObject(Deserializer& reader, const char* tag, Store store) {
	reader.match('{');
	const char* name = nullptr;
	while (*(name = reader.readNextTagOrAttributeName()) != 0) {
		if (!reader.valueIsNested()) {
			store(name, reader);
		}
		reader.exitTag(name);
	}
	reader.exitTag(tag, true);
}
