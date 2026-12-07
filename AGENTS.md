# Repository-wide development instructions

## Mandatory reference: the actual HedgeHog public source code

The canonical implementation reference for this project is the **actual source code** in the public HedgeHog repository:

- Repository: https://gitlab.com/eranlambooij/hedgehog-public
- Project ID: 82404289

This is a hard requirement for every development task, not a suggestion.

### Non-negotiable rules

1. **Inspect source before implementing.** Locate and read the relevant HedgeHog source files, modules, assets, and tests before changing the corresponding feature in this repository.
2. **Source code is authoritative.** Port or faithfully adapt the actual implementation and its behavior to this project's Rust, Tauri, React, and TypeScript architecture. Do not substitute the HedgeHog website, help pages, manuals, API summaries, screenshots, or assumptions for source inspection.
3. **No reinventing or approximating.** If this project has a feature similar to one in HedgeHog, compare both implementations and bring the project into parity with the source. Do not create a merely similar or newly invented behavior where a source implementation exists.
4. **Cover the whole feature.** Source comparison includes business logic, rules and edge cases, state transitions, frontend structure and interaction, visual presentation, animation choreography/timing, dice, cube, checkers, sound/feedback, keyboard and pointer input, and responsive behavior wherever present in HedgeHog.
5. **Trace dependencies.** Follow the source implementation through its callers, state, workers, assets, styles, and tests. Do not port an isolated function while omitting the surrounding behavior it depends on.
6. **Verify against the source.** Add or update tests that compare observable behavior with HedgeHog wherever practical, including edge cases. A passing local test suite or green CI alone does not establish source parity.
7. **Be transparent about access.** If the actual source, a required asset, or a relevant implementation cannot be retrieved or inspected, stop short of claiming parity. State exactly what source material is unavailable and continue only with work that can be grounded in inspected source.
8. **Document provenance.** For substantial ports, record the HedgeHog source paths/revision used and the corresponding project files changed, so the adaptation can be audited later.
9. **Keep the user's project constraints.** Preserve the project's offline-first behavior and existing architecture unless the user explicitly directs otherwise. Do not rebuild or publish an EXE unless explicitly requested.

## Current priority: complete the Play/gameplay section

The first priority is to bring the complete Play experience into parity with the HedgeHog public source before moving to other application sections. This includes, at minimum, game rules and move generation, match/cube behavior, board layout, checker movement, click and drag interactions, dice behavior, keyboard controls, undo/confirmation, forced moves, bearing off, animations, sound/feedback, and responsive frontend behavior wherever those features exist in HedgeHog.

Do not mark Play complete until the relevant HedgeHog source has been inspected, the implementation has been compared end-to-end, and remaining differences have been resolved or explicitly documented as genuine project constraints.

## Working style

- Work in coherent feature slices and atomic commits rather than scattered cosmetic changes.
- Prioritize real behavior and parity gaps over low-value cleanup.
- Keep progress reports concise and evidence-based. Give exact commit, test, and CI evidence when claiming a result.
- Do not modify `main` or unrelated pull requests unless explicitly authorized.
