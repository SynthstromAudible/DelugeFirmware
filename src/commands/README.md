# deluge_commands

The undo history's API (`deluge::commands`), as `docs/dev/code_layout_north_star.md` places it: "the mutation gate and
undo".

- `deluge.commands.history` (`history.cppm`, its implementation unit `history.cpp`): `History`. A write's
  `project::Transaction` becomes a step through `commit()`, or joins a run's step. `undo()` and `redo()` restore a
  step's pairs, and `open_visit()` gives a `Visit`, which holds writes in a step of their own until they are committed
  or put back. An empty transaction commits nothing.
- `deluge.commands.run` (`run.cppm`): `Run`, a run of writes that is one step while that step is the newest (a knob
  turn, a gesture, a recording pass). Dropping the handle ends it.
- `deluge.commands.steps` (`steps.cppm`): `StepId` and `kNoStep`, `NoStep` (what a write with no room for a step does),
  and `Steps`, the step store the history runs over.

Rules:
- Import or include only `project/`, `base/error.h`, `base/contract/` and the standard library (`scripts/layers.toml`).
- No step kind and no gate. The frontend names a step by its `StepId` (its label, its views) and asks its own gates
  before it commits.
- Runs on the interaction tier, from SDRAM (the `[[placement]]` row): never on the render.

For now the app gives `History` a step store over the legacy action logger (`src/deluge/model/action/logger_steps.h`).
When the history holds its own steps, `Steps` goes: `History` is then made from the project model, its change feed and
its budget.
