## Intended result

<!-- What changes for players or contributors, and why. Link the issue if there is one. -->

## Verification

<!-- The commands you ran and their results (counts, checksums), on which platform and build tier. -->

## Not covered

<!-- What you did not test, and why. -->

## Checklist

<!-- Delete the items that don't apply. -->

- [ ] Changes what the simulation computes: `SIM_REVISION` is bumped, the committed match record is re-recorded, and `ci:full` is added.
- [ ] Changes save, replay or network formats: older files still load, or the break is called out above.
- [ ] Changes how the game looks or feels: a screenshot or a sentence on how it plays is included.
- [ ] Performance change: the `tools/perf_ab.py` table is included.
- [ ] Adds or upgrades a runtime dependency: licence, size and platform coverage are noted for maintainer approval.
- [ ] Documentation that describes the changed behavior is updated.

See [AGENTS.md](https://github.com/Globulation2/glob2/blob/master/AGENTS.md#review-and-merge) for the review and CI rules.
