"""Where trained runs live. train.py names each folder YYYYMMDD_HHMM_<run>, so the newest
run of a name is found by its prefix; older folders without the prefix still resolve."""
from __future__ import annotations

import re
from pathlib import Path

RUNS = Path(__file__).resolve().parent.parent / "runs"
STAMP = re.compile(r"^\d{8}_\d{4}_")


def resolve(run: str) -> Path:
    """runs/<run> if `run` already carries a stamp or no stamped run of that name exists,
    else the newest runs/YYYYMMDD_HHMM_<run>."""
    if STAMP.match(run):
        return RUNS / run
    stamped = sorted(p for p in RUNS.glob(f"*_{run}")
                     if p.is_dir() and STAMP.match(p.name) and p.name[14:] == run)
    return stamped[-1] if stamped else RUNS / run
