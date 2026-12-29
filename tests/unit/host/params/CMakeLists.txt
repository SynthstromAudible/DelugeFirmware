# Specs for the rows of the runtime's param collections (src/host/params), which they check against the Deluge
# instrument's table and the global effectable's.
deluge_specs_driver(host_params_specs TREES host arm
  LIBRARIES deluge_host_params deluge_instruments_classic_public deluge_host_chains deluge_plugin_types)
