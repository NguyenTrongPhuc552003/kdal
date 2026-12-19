"""Row Q1 of docs/ci-runner-retry-20261219.md."""
import importlib.util
import os
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("runner_retry", os.path.join(HERE, "runner-retry.py"))
rr = importlib.util.module_from_spec(spec)
spec.loader.exec_module(rr)


MISS = ["The job was not acquired by Runner of type hosted even after multiple attempts",
        "Due to capacity constraints, jobs targeting macOS arm64 runners may experience longer queue times."]


def job(name, conclusion, steps=0, annotations=None):
    if annotations is None:
        annotations = MISS if conclusion in ("cancelled", "failure") and not steps else []
    return {"name": name, "conclusion": conclusion, "annotations": annotations,
            "steps": [{"name": f"step {i}", "conclusion": conclusion} for i in range(steps)]}


# kdal's miss of 2026-12-14 (macos run 49380619254), as the API listed it
MISSED = [[job("build-and-smoke / smoke tests", "cancelled")]]


class Decide(unittest.TestCase):
    def test_runner_misses_are_retried(self):
        for jobs in MISSED:
            self.assertEqual(rr.decide(jobs, 1, "failure"), "retry")

    def test_a_real_failure_is_not(self):
        jobs = [job("build-and-smoke / smoke tests", "failure", 6)]
        self.assertTrue(rr.decide(jobs, 1, "failure").startswith("no: started and failed"))

    def test_a_mix_is_not(self):
        jobs = MISSED[0] + [job("other", "failure", 6)]
        self.assertTrue(rr.decide(jobs, 1, "failure").startswith("no: started and failed"))

    def test_cancelled_by_a_person_is_not(self):
        jobs = [job("x (macOS)", "cancelled", annotations=["The run was canceled by @someone."])]
        self.assertTrue(rr.decide(jobs, 1, "cancelled").startswith("no: not a runner miss"))

    def test_only_the_first_attempt(self):
        self.assertTrue(rr.decide(MISSED[0], 2, "failure").startswith("no: attempt 2"))

    def test_a_pass_is_left_alone(self):
        self.assertEqual(rr.decide([job("x", "success", 3)], 1, "success"), "no: the run passed")


if __name__ == "__main__":
    unittest.main()
