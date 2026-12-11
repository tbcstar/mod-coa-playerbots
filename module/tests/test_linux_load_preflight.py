"""Tests for the fork-retargeted Linux load preflight phase validation.

The validation itself is pure Python (no Linux /proc access), so it runs on any
platform; only the host facts part is Linux-only.
"""
import importlib.util
import tempfile
import unittest
from pathlib import Path

TOOLS = Path(__file__).resolve().parents[2] / "tools"
_spec = importlib.util.spec_from_file_location("linux_load_preflight", TOOLS / "linux_load_preflight.py")
preflight = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(preflight)

BASE_CONF = """\
CoaBots.Enable = 1
CoaBots.Scheduling.Enable = {schedule}
CoaBots.Scheduling.Adaptive = {adaptive}
CoaBots.Budgets.Enable = {budgets}
CoaBots.Spells.OptimizeRankLookup = {optimize}
CoaBots.Spells.LazyCleanseScan = {lazy}
CoaBots.RandomSpawn.AutoLogin = {auto}
CoaBots.RandomSpawn.MaxCount = {max_count}
CoaBots.RandomSpawn.BatchSize = 5
CoaBots.RandomSpawn.BatchIntervalMs = 500
"""


def write_conf(**overrides):
    values = dict(schedule=0, adaptive=0, budgets=0, optimize=0, lazy=0,
                  auto=0, max_count=3)
    values.update(overrides)
    tmp = tempfile.NamedTemporaryFile("w", suffix=".conf", delete=False, encoding="utf-8")
    tmp.write(BASE_CONF.format(**values))
    tmp.close()
    return Path(tmp.name)


class LoadPreflightPhaseConfigTests(unittest.TestCase):
    def test_a1_requires_all_switches_off(self):
        path = write_conf()
        try:
            parsed = preflight.validate_phase_config(preflight.parse_config(path), "A1-no-model")
        finally:
            path.unlink()
        self.assertEqual(parsed, {"schedule_enabled": False, "adaptive": False})

    def test_a2_requires_scheduling_adaptive_and_budgets(self):
        path = write_conf(schedule=1, adaptive=1, budgets=1)
        try:
            parsed = preflight.validate_phase_config(preflight.parse_config(path), "A2-model")
        finally:
            path.unlink()
        self.assertTrue(parsed["schedule_enabled"])
        self.assertTrue(parsed["adaptive"])
        self.assertTrue(parsed["budgets"])

    def test_a2_rejects_disabled_scheduling(self):
        path = write_conf(schedule=0, adaptive=1, budgets=1)
        try:
            with self.assertRaises(ValueError) as ctx:
                preflight.validate_phase_config(preflight.parse_config(path), "A2-model")
        finally:
            path.unlink()
        self.assertIn("CoaBots.Scheduling.Enable", str(ctx.exception))

    def test_a3_requires_spell_caches(self):
        path = write_conf(schedule=1, adaptive=1, budgets=1, optimize=1, lazy=1)
        try:
            parsed = preflight.validate_phase_config(preflight.parse_config(path), "A3-social")
        finally:
            path.unlink()
        self.assertTrue(parsed["spells_optimize"])
        self.assertTrue(parsed["spells_lazy"])

    def test_l3_requires_enabled_bots_and_spawn_limits(self):
        path = write_conf(schedule=1, adaptive=1, budgets=1, optimize=1, lazy=1,
                          auto=1, max_count=500)
        try:
            parsed = preflight.validate_phase_config(preflight.parse_config(path), "L3-250")
        finally:
            path.unlink()
        self.assertEqual(parsed["spawn_max_count"], 500)

    def test_l3_rejects_low_spawn_cap(self):
        path = write_conf(schedule=1, adaptive=1, budgets=1, optimize=1, lazy=1,
                          auto=1, max_count=100)
        try:
            with self.assertRaises(ValueError) as ctx:
                preflight.validate_phase_config(preflight.parse_config(path), "L3-250")
        finally:
            path.unlink()
        self.assertIn("CoaBots.RandomSpawn.MaxCount", str(ctx.exception))

    def test_missing_key_is_reported(self):
        tmp = tempfile.NamedTemporaryFile("w", suffix=".conf", delete=False, encoding="utf-8")
        tmp.write("CoaBots.Enable = 1\nCoaBots.Scheduling.Enable = 0\n")
        tmp.close()
        path = Path(tmp.name)
        try:
            with self.assertRaises(ValueError) as ctx:
                preflight.validate_phase_config(preflight.parse_config(path), "A1-no-model")
        finally:
            path.unlink()
        self.assertIn("CoaBots.Scheduling.Adaptive", str(ctx.exception))


if __name__ == "__main__":
    unittest.main()
