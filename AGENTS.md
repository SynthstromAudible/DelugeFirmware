# Notes for coding agents

This is the firmware for the Synthstrom Deluge. `README.md` says how to build it and `docs/CONTRIBUTING.md` how to
contribute. Before you commit a change to the firmware (`src/`) or its tests (`tests/`), check it as
`docs/CONTRIBUTING.md` says under "Checking a change":

- **Format it.** `./dbt format --changed` formats the staged files, as the pre-commit hook does.
- **Build and run the tests.** `./dbt test`. The tests built on the firmware build only on Linux (`tests/README.md`).
- **Check it with clang-tidy.** `./dbt tidy` checks the lines the branch changes since main, as CI's review does.
  Fix what it finds, but for the findings CONTRIBUTING says to leave. Don't change correct code to quiet a finding
  which doesn't match it: say so in the pull request.
