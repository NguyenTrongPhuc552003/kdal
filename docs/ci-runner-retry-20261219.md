# CI: one retry when a hosted runner never came (2026-12-19)

**Status:** design and expectations, written before the change; the same
change as ELMOS's `docs/developer/ci-runner-retry-20261219.md` (ELMOS
pull request #62). **[F]** observed, **[P]** proposal.

## The problem [F]

The scheduled `macos` run on `main` of 2026-12-14 (49380619254) ended red. In each, the macOS job has no steps and no runner, and
GitHub's annotation says "The job was not acquired by Runner of type
hosted even after multiple attempts". The job is cancelled after 15
minutes; no code ran, but the run reads as a failure. The next run passed
each time.

## The change [P]

`.github/workflows/runner-retry.yml` runs when `macos` completes on
`main`. `scripts/ci/runner-retry.py` reruns the failed jobs once
(`gh run rerun --failed`) only when it is the run's first attempt, the run
did not succeed, and every failed or cancelled job has no steps and
carries GitHub's "not acquired by Runner" annotation. A job that started
and failed, or one a person cancelled, is never retried. The workflow has
`actions: write` and nothing else.

## Expectations

| Row | Check | Expected |
| - | - | - |
| Q1 | `scripts/ci/test_runner_retry.py` (the miss above, a real failure, a mix, a second attempt, a success, a job cancelled by a person) | retry only for the miss on attempt 1 |
| Q2 | the next `macos` run on `main` | `runner retry` is triggered (skipped when the run passed) |
| Q3 | the next runner miss on `main` | retried once, without a person; recorded when it happens |

## Results (pull request #69)

| Row | Result |
| - | - |
| Q1 | holds: 6 tests pass in CI and locally [F]. The workflow's own commands, run by hand against real runs, decide "retry" for ELMOS's miss (macos 50272273083, attempt 1), "no" for its second attempt, and "no: started and failed" for three real failures (kdal 44885116332, elmos 50074227619, haven 50460355374) [F] |
| Q2 | holds: the `macos` runs on `main` after the merge (all passed) triggered `runner retry`, which skipped itself each time (first: run 50465177400) [F] |
| Q3 | open until the next runner miss |
