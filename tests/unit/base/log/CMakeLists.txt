# Specs for deluge.base.log (src/base/log.cppm) on the host sink: captures, runtime levels and the unexpected-error
# count. The host tree only: the sink renders through the Rust renderer the host spec umbrella carries.
deluge_specs_driver(log_specs TREES host LIBRARIES deluge_spec deluge_midi deluge_base_log)
