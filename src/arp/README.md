# deluge_arp

The arpeggiator's params: one table of the sixteen values every arp plays by, whoever holds it (`params.h`); the
words an arp plays by in one block, as its owner's param set resolved them (`values.h`); and the names a param
element gives them (`element_names.h`). A param is named `project::ParamTarget{ParamSpace::ARP, id}` on any owner,
with its id from this table.

Rules:
- Include only `plugin/types/` and the standard library (`scripts/layers.toml`).
- Ids are dense from 0 in the table's order.
- The north star places the arpeggiator with the other note devices, at `note_devices/`
  (`docs/dev/code_layout_north_star.md`).
