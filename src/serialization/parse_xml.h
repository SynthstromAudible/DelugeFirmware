#pragma once

#include "serialization/value.h"
#include <optional>
#include <string_view>

namespace deluge::serialization {

/// @brief Parse one Deluge-format XML document into a format-agnostic Value tree.
///
/// Transitional: the firmware reads main's XML files only until B, when the upgrader writes the clean format and
/// XML leaves the firmware; removed by B.
///
/// The document is a Map of its top-level elements, in order: the root, and in older files the
/// firmwareVersion / earliestCompatibleFirmware elements written as its siblings ahead of it.
///
/// An element becomes a Map; each attribute `name="val"` becomes a Scalar
/// entry (name -> val), in document order; a text-only element with no
/// attributes and no child elements (`<n>text</n>`) becomes a Scalar entry
/// (n -> text); a structured child element becomes a nested Map entry;
/// repeated child element names produce repeated ordered entries in the
/// parent Map (never merged/overwritten); a self-closing element (`<n/>`)
/// becomes an empty Map entry. The `<?xml ...?>` prolog, if present, is
/// skipped, as is a leading/trailing DOCTYPE-free run of whitespace.
///
/// This parser does not disambiguate the attributes-and-text-together case:
/// the Deluge format never mixes them on one element, so "has attributes or
/// child elements" always yields a Map and "text only, no attributes, no
/// children" always yields a Scalar.
///
/// Values are raw text with the five predefined XML entities unescaped
/// (&amp; &lt; &gt; &quot; &apos;); no other numeric/entity references are
/// interpreted. Comments (<!-- ... -->) are skipped wherever whitespace is
/// permitted.
///
/// @param xml The XML text.
/// @return The tree, or std::nullopt on any malformed input (unterminated tags, mismatched
///         open/close names, non-element text between or after the top-level elements, etc).
[[nodiscard]] std::optional<Value> parse_xml(std::string_view xml);

} // namespace deluge::serialization
