// How much room each object of an unbuilt class is given (unbuilt_placeholders.cpp). unbuilt_objects.cpp checks each
// class fits.
#pragma once
#include <cstddef>

inline constexpr std::size_t kUnbuiltObjectBytes = 65536;
