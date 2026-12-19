/// @file
/// @brief Log lines: channels with a compile-time floor and a runtime level, writing deferred frames to the event
///        stream; on host builds, captures and stderr.

export module deluge.base.log;
// A log call's API is written in the site module's format types.
export import deluge.base.site;
export import :channel;
export import :capture;
