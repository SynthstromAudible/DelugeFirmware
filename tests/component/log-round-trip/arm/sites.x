/* The device image's placement of the call-site records and channel name records (deluge-sdk's deluge-events-emit
   links the same, as deluge_events_sites.x and deluge_events_channel_names.x): never loaded. The sites lie at address
   0, so a record's address is its site id, which one movw loads; they start at 16, since ids below it are the event
   stream's reserved sites. */
SECTIONS {
    .deluge.sites 0 (INFO) : { . = 16; *(.deluge.sites) }
    .deluge.channel_names 0 (INFO) : { KEEP(*(.deluge.channel_names)) }
} INSERT AFTER .comment;
ASSERT(SIZEOF(.deluge.sites) < 65536, "call-site records past movw's 16 bits");
