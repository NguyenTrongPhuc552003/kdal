#!/usr/bin/env python3
"""Retry a run once when its failed jobs never got a hosted runner.

Usage: runner-retry.py JOBS_JSON ATTEMPT CONCLUSION

JOBS_JSON is the run's jobs as the REST API lists them
(GET /repos/{repo}/actions/runs/{id}/jobs, the "jobs" array or the whole
reply). Prints "retry" or "no: <why>" and exits 0 either way; the caller
reruns the failed jobs on "retry" (docs/developer/ci-runner-retry-20261219.md).

A job never got a runner when it failed or was cancelled with no steps
and its annotations say so ("The job was not acquired by Runner of type
hosted even after multiple attempts"); a job cancelled by a person has no
steps either but no such annotation, and is not retried. Each job may
carry "annotations": the messages of its check run's annotations.
"""
import json
import sys

BAD = ("failure", "cancelled", "timed_out", "startup_failure")
NO_RUNNER = "not acquired by Runner"


def decide(jobs, attempt, conclusion):
    if int(attempt) != 1:
        return f"no: attempt {attempt}, only the first is retried"
    if conclusion == "success":
        return "no: the run passed"
    failed = [j for j in jobs if j.get("conclusion") in BAD]
    if not failed:
        return "no: no failed job"
    started = [j["name"] for j in failed if j.get("steps")]
    if started:
        return "no: started and failed: " + ", ".join(started)
    other = [j["name"] for j in failed if not any(NO_RUNNER in m for m in j.get("annotations", []))]
    if other:
        return "no: not a runner miss: " + ", ".join(other)
    return "retry"


def main():
    with open(sys.argv[1]) as f:
        data = json.load(f)
    jobs = data["jobs"] if isinstance(data, dict) else data
    print(decide(jobs, sys.argv[2], sys.argv[3]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
