#!/usr/bin/env python3
"""Read-only Linux preflight for a planned worldserver load-test phase.

This command never starts/stops worldserver and never starts Bot traffic. It
only validates the host, process, log and the local CoA Bot cost knobs that a
load phase depends on.

Adapted from the valley51 tooling for this fork: that fork's phases were gated
on a local Ollama "HumanLike" model, which this fork does not ship. The phase
names are kept for command-line and report compatibility, but they now select
the local performance switches (scheduling/adaptive/budgets/spell caches).
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import platform
import sys

CONFIG_KEYS = {
    "schedule_enabled": "CoaBots.Scheduling.Enable",
    "adaptive": "CoaBots.Scheduling.Adaptive",
    "budgets": "CoaBots.Budgets.Enable",
    "spells_optimize": "CoaBots.Spells.OptimizeRankLookup",
    "spells_lazy": "CoaBots.Spells.LazyCleanseScan",
    "bots_enabled": "CoaBots.Enable",
    "spawn_auto_login": "CoaBots.RandomSpawn.AutoLogin",
    "spawn_max_count": "CoaBots.RandomSpawn.MaxCount",
    "spawn_batch_size": "CoaBots.RandomSpawn.BatchSize",
    "spawn_batch_interval_ms": "CoaBots.RandomSpawn.BatchIntervalMs",
}
PHASE_EXPECTATIONS = {
    "A1-no-model": {"schedule_enabled": False, "adaptive": False},
    "A2-model": {"schedule_enabled": True, "adaptive": True, "budgets": True},
    "A3-social": {"schedule_enabled": True, "adaptive": True, "budgets": True,
                  "spells_optimize": True, "spells_lazy": True},
    # L3 is the first capacity tier: every local performance switch enabled.
    "L3-250": {"schedule_enabled": True, "adaptive": True, "budgets": True,
               "spells_optimize": True, "spells_lazy": True},
    "L3-500": {"schedule_enabled": True, "adaptive": True, "budgets": True,
               "spells_optimize": True, "spells_lazy": True},
    "L4-1000": {"schedule_enabled": True, "adaptive": True, "budgets": True,
                "spells_optimize": True, "spells_lazy": True},
}


def parse_config(path: Path) -> dict[str, str]:
    values: dict[str, str] = {}
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.split("#", 1)[0].split(";", 1)[0].strip()
        if not line or "=" not in line:
            continue
        key, value = line.split("=", 1)
        values[key.strip()] = value.strip().strip('"').strip("'")
    return values


def as_bool(value: str, key: str) -> bool:
    normalized = value.strip().lower()
    if normalized in {"1", "true", "yes", "on"}:
        return True
    if normalized in {"0", "false", "no", "off"}:
        return False
    raise ValueError(f"{key} must be a boolean value, got {value!r}")


def validate_phase_config(values: dict[str, str], phase: str) -> dict[str, object]:
    if phase not in PHASE_EXPECTATIONS:
        raise ValueError(f"unsupported phase: {phase}")
    expected = PHASE_EXPECTATIONS[phase]
    actual: dict[str, object] = {}
    for field in ("schedule_enabled", "adaptive", "budgets", "spells_optimize", "spells_lazy"):
        if field not in expected:
            continue
        key = CONFIG_KEYS[field]
        if key not in values:
            raise ValueError(f"config is missing required key: {key}")
        value = as_bool(values[key], key)
        actual[field] = value
        if value != expected[field]:
            raise ValueError(
                f"{key}={value!r} conflicts with {phase}; expected {expected[field]!r}"
            )
    if phase.startswith(("L3-", "L4-")):
        for field in ("bots_enabled", "spawn_auto_login"):
            key = CONFIG_KEYS[field]
            if key not in values or not as_bool(values[key], key):
                raise ValueError(f"{key} must be enabled for {phase}")
            actual[field] = True
        numeric_limits = {
            "spawn_max_count": ((1000, 2000) if phase.startswith("L4-") else (500, 1000)),
            "spawn_batch_size": (1, 5),
            "spawn_batch_interval_ms": (500, 60000),
        }
        for field, (minimum, maximum) in numeric_limits.items():
            key = CONFIG_KEYS[field]
            if key not in values:
                raise ValueError(f"config is missing required key: {key}")
            value = int(values[key])
            if not minimum <= value <= maximum:
                raise ValueError(
                    f"{key}={value!r} conflicts with {phase}; expected {minimum}..{maximum}"
                )
            actual[field] = value
    return actual


def read_host_facts(pid: int) -> dict[str, object]:
    proc = Path("/proc") / str(pid)
    if not proc.is_dir():
        raise ValueError(f"worldserver PID {pid} is not present in /proc")
    exe = os.readlink(proc / "exe").removesuffix(" (deleted)")
    if Path(exe).name != "worldserver":
        raise ValueError(f"PID {pid} executable is not worldserver: {exe}")
    stat = (proc / "stat").read_text(encoding="ascii")
    if stat.rfind(")") < 0:
        raise ValueError("malformed worldserver /proc stat")
    status = (proc / "status").read_text(encoding="ascii")
    vmrss = next((line.split()[1] for line in status.splitlines() if line.startswith("VmRSS:")), None)
    mem_total = None
    for line in Path("/proc/meminfo").read_text(encoding="ascii").splitlines():
        if line.startswith("MemTotal:"):
            mem_total = int(line.split()[1]) * 1024
            break
    cpu_model = "unknown"
    for line in Path("/proc/cpuinfo").read_text(encoding="ascii", errors="replace").splitlines():
        if line.lower().startswith(("model name", "hardware")) and ":" in line:
            cpu_model = line.split(":", 1)[1].strip()
            break
    cgroup_lines = (proc / "cgroup").read_text(encoding="ascii").splitlines()
    cgroup_v2 = any(line.startswith("0::") for line in cgroup_lines)
    return {
        "pid": pid,
        "executable": exe,
        "rss_kb": int(vmrss) if vmrss else None,
        "logical_cpus": os.cpu_count() or 1,
        "memory_total_bytes": mem_total,
        "cpu_model": cpu_model,
        "kernel": platform.release(),
        "cgroup_v2": cgroup_v2,
    }


def run_preflight(pid: int, log_path: Path, config_path: Path, phase: str,
                  ollama_url: str | None = None) -> dict[str, object]:
    # ``ollama_url`` is kept for call-site compatibility with the valley51 runner;
    # this fork has no local model to preflight.
    if not sys.platform.startswith("linux"):
        raise RuntimeError("live load-test preflight is Linux-only; do not run on macOS or Windows")
    if sys.version_info < (3, 10):
        raise RuntimeError("Python 3.10+ is required")
    facts = read_host_facts(pid)
    if not log_path.is_file() or not os.access(log_path, os.R_OK):
        raise ValueError(f"worldserver log is missing or unreadable: {log_path}")
    config_values = parse_config(config_path)
    phase_config = validate_phase_config(config_values, phase)
    return {
        "phase": phase,
        "platform": platform.platform(),
        "host": facts,
        "log": str(log_path.resolve()),
        "config": str(config_path.resolve()),
        "phase_config": phase_config,
        "live_load_started": False,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pid", type=int, required=True)
    parser.add_argument("--log", type=Path, required=True)
    parser.add_argument("--config", type=Path, required=True)
    parser.add_argument("--phase", choices=PHASE_EXPECTATIONS, required=True)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    try:
        result = run_preflight(args.pid, args.log, args.config, args.phase)
        rendered = json.dumps(result, indent=2)
        if args.output:
            args.output.parent.mkdir(parents=True, exist_ok=True)
            args.output.write_text(rendered + "\n", encoding="utf-8")
        print("LINUX_LOAD_PREFLIGHT=PASS")
        print(rendered)
        return 0
    except (OSError, ValueError, RuntimeError) as exc:
        print(f"LINUX_LOAD_PREFLIGHT=FAIL: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
