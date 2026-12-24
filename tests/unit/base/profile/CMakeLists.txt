# Specs for deluge.base.profile (src/base/profile.cppm) on the host sink: spans, counters and stats as records. The
# host tree only: the sink renders through the Rust renderer the host spec umbrella carries.
deluge_specs_driver(profile_specs TREES host LIBRARIES deluge_spec deluge_midi deluge_base_profile)
