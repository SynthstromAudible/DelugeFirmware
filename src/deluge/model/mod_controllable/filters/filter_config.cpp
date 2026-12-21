#include "filter_config.h"
#include "effects/words.h"

char const* filterRouteToString(FilterRoute route) {
	return deluge::effects::to_string(route).data(); // a view of a string literal
}

FilterRoute stringToFilterRoute(char const* string) {
	return deluge::effects::parse_filter_route(string);
}
