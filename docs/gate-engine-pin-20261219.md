# The gate engine's pin, held twice (XC-13, 2026-12-19)

**[F]** observed, **[P]** proposal.

**The problem [F].** The quality gate's engine is haven's `tools/gate/` at
the commit in `quality/gate.json`; the workflows fetch haven's
`gate-tools` action at a commit too (`ci.yml`, `weekly-deep.yml`). The
copies agreed on 2026-12-19 (`e1aef81` everywhere), but nothing checked
it: moving one and forgetting the other would run the gate's tools from
one commit and its engine from another.

**The change [P].** The check lives in haven's template
(`tools/gate/templates/repo-gate.sh`, haven #304), which `scripts/gate` must
equal (the gate's copy-drift rule: the first CI run of this pull request
failed on it with the check in `scripts/gate` alone). The engine pin moves
from `e1aef81` to `08617fe` in all three places, `tools/gate/` unchanged
between them. `scripts/gate` refuses to run (exit 2) when a workflow
pins `gate-tools` at another commit than `quality/gate.json`, and names
the file and line. It runs at the start of every gate, locally and in CI.

| Row | Check | Expected | Result |
|---|---|---|---|
| X1 | `scripts/gate doctor` with the copies as they are | runs | holds: exit 0 [F] |
| X2 | the same with one workflow at another commit | exit 2, the file and line named | holds: exit 2, `.github/workflows/weekly-deep.yml:33` named [F] |
| X3 | the CI quality gate on the pull request | passes | holds at pin `08617fe` (the first run, with the check only in `scripts/gate`, failed on copy drift, see above) [F] |
