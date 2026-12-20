#include "support/spec_main.h"
#include <cppspec.hpp>

import std;
import deluge.base.site;

using deluge::site::channel_hash;

static_assert(channel_hash("") == 0x811c9dc5U);
static_assert(channel_hash("a") == 0xe40c292cU);
static_assert(channel_hash("rust") == 0x1d3fbde7U);
static_assert(channel_hash("storage") == 0x01ca9a66U);
static_assert(channel_hash("memory") == 0x84e9f1aeU);

describe site_channel_hash(
    "deluge.base.site channel hash", $ {
	    it(
	        "is FNV-1a over the name's bytes, as the device and the host tools compute it", _ {
		        constexpr std::uint32_t kHash = channel_hash("stream_bench");
		        expect(kHash).to_equal(0xde8a396cU);
	        });
    });

DELUGE_SPEC(site_channel_hash_spec, site_channel_hash)
