# deluge_note_devices_arp

The arpeggiator's public params, the module `deluge.note_devices.arp.params` (`params.cppm`): one table of the
sixteen values every arp plays by, whoever holds it (`:table`); the words an arp plays by in one block, as its owner's
param set resolved them (`:values`); and the names a param element gives them (`:names`). A param is named
`project::ParamTarget{ParamSpace::ARP, id}` on any owner, with its id from this table.

Rules:
- Import or include only `plugin/types/` and the standard library (`scripts/layers.toml`).
- Ids are dense from 0 in the table's order.
- Every body is `constexpr`: the table is data an importer folds, and the module emits no function of its own.
- The arpeggiator's runtime joins this directory as sibling modules when it leaves the legacy tree.
