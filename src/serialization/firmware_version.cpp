#include "serialization/firmware_version.h"
#include "serialization/semver.h"
#include <string_view>

FirmwareVersion FirmwareVersion::parse(std::string_view version_string) {
	const bool community = version_string.starts_with('c');
	const Type type = community ? Type::Community : Type::Official;
	if (community) {
		version_string.remove_prefix(1);
	}
	auto parse_result = SemVer::parse(version_string);
	if (!parse_result) {
		return {Type::Unknown, SemVer{}};
	}
	return FirmwareVersion{type, parse_result.value()};
}
