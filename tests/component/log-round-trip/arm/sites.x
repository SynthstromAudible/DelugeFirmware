/* The device image's placement of the call-site records (deluge-sdk's deluge-events-emit links the same, as
   deluge_events_sites.x): never loaded, at address 0, so a record's address is its site id, which one movw loads. The
   records start at 16: ids below it are the event stream's reserved sites. */
SECTIONS {
    .deluge.sites 0 (INFO) : { . = 16; *(.deluge.sites) }
} INSERT AFTER .comment;
ASSERT(SIZEOF(.deluge.sites) < 65536, "call-site records past movw's 16 bits");
