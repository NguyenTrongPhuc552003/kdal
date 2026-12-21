# Workflow steps run with pipefail (A3-X1, 2026-12-21)

**[F]** observed, **[S]** source, **[P]** proposal.

**The problem.** A `run:` step with no `shell:` runs as `bash -e {0}`,
without `pipefail`; `shell: bash` runs it as `bash --noprofile --norc -eo
pipefail {0}` [S, GitHub's workflow syntax for `jobs.<id>.steps[*].shell`;
F, ELMOS run 44997888799 logs `shell: /usr/bin/bash -e {0}`]. So in
`cmd | tee log | tail -5` a failing `cmd` passes the step:
`bash -e -c 'false | tee /dev/null; echo on'` prints `on`, while
`bash -eo pipefail` exits 1 [F]. The third audit (2026-12-21) found it in
ELMOS's demo release, where both boot gates (D4, D7) could pass with no
marker (A3-E1); a scan of the three repositories found 33 steps with a
pipe and no `pipefail`, among them HAVEN's campaign scoring
(`score.py ... | tee`) and the try and demo releases' "is the tag new"
checks [F].

**The change [P].** `defaults: run: shell: bash` at the top of every
workflow whose jobs run only on Linux or macOS (the reusable workflows that
also run on Windows, HAVEN's `host-tests.yml` and ELMOS's `go.yml`, keep
their shells: their steps have no pipes); a job-level default where a
workflow also has a Windows job. Readers that stop early would now fail a
step on SIGPIPE, so they read everything: `grep -q` becomes
`grep ... >/dev/null`, `head -1` becomes `sed -n 1p`.

| Row | Check | Expected | Result |
|---|---|---|---|
| P1 | the scan (every step with a pipe outside a quoted string, shell not bash, no `pipefail`) | 0 steps, from 33 | holds: 0 [F] |
| P2 | the pull request's CI, and the scheduled workflows dispatched on the branch where they publish nothing (weekly deep; HAVEN's campaign controls and board kit without publishing) | pass as on `main` | holds: ci 50830018935 and weekly deep 50829082188 pass [F] |
| P3 | the release, SDK, try, R1 and demo workflows (they publish) | checked by reading; first real run after the merge watched | open until then |
