#!/usr/bin/env python3
"""Convert the wowstar.online talent data file into the BotTalentBuilds reference JSON.

The site publishes the same dataset at one asset URL:

    https://wowstar.online/talent/data/builds.js?v=<yyyymmdd>

which starts with a comment line and then assigns ``window.COA_BUILDS = [...];``
to a 70-entry array (one curated build per class specialization, mirrored from
kami-labs.fr/ascension/builds). This tool never invents builds: it validates the
array, keeps every published field verbatim (``alloc`` included) and adds only
the derived ``picks`` list that BotTalentBuilds reads (``entry`` + ``rank``;
the row level is filled at load time from CoATalentEntry.RequiredLevel, the
client Talent.dbc value).

Provenance is copied into the output (source URL + site version + fetch date +
the input file's sha256), so a loaded reference file can always be traced back
to the page it came from.

Usage:
    python tools/import_wowstar_builds.py \
        --input wowstar-builds-20261211.js \
        --output reference/wowstar-talent-builds.json \
        --source-url "https://wowstar.online/talent/data/builds.js?v=20261207" \
        --site-version 20261207 --fetched-at 2026-12-11
"""
from __future__ import annotations

import argparse
import hashlib
import json
from datetime import datetime, timezone
from pathlib import Path
import re
import sys

EXPECTED_BUILDS = 70
ARRAY_RE = re.compile(r"window\.COA_BUILDS\s*=\s*(\[.*\]);?\s*$", re.DOTALL)


def load_published(path: Path) -> tuple[list[dict], str]:
    text = path.read_text(encoding="utf-8-sig")
    match = ARRAY_RE.search(text)
    if not match:
        raise ValueError("no 'window.COA_BUILDS = [...];' assignment found in the input")
    builds = json.loads(match.group(1))
    if not isinstance(builds, list):
        raise ValueError("COA_BUILDS is not an array")
    return builds, text


def validate(builds: list[dict]) -> None:
    if len(builds) != EXPECTED_BUILDS:
        raise ValueError(f"expected {EXPECTED_BUILDS} builds, found {len(builds)}")
    seen_ids: set[str] = set()
    seen_specs: set[str] = set()
    for index, build in enumerate(builds):
        where = f"build[{index}] {build.get('id')!r}"
        if not isinstance(build, dict):
            raise ValueError(f"{where}: not an object")
        for field in ("id", "name", "classSlug", "specId", "role", "alloc", "source"):
            if field not in build:
                raise ValueError(f"{where}: missing required field {field!r}")
        if build["id"] in seen_ids:
            raise ValueError(f"{where}: duplicate id")
        seen_ids.add(build["id"])
        spec_key = f"{build['classSlug']}:{build['specId']}"
        if spec_key in seen_specs:
            raise ValueError(f"{where}: duplicate class:spec {spec_key}")
        seen_specs.add(spec_key)
        if not str(build["source"]).startswith("https://kami-labs.fr/"):
            raise ValueError(f"{where}: unexpected source URL {build['source']!r}")
        alloc = build["alloc"]
        if not isinstance(alloc, list) or not alloc:
            raise ValueError(f"{where}: alloc must be a non-empty array")
        total = 0
        for pair in alloc:
            if not (isinstance(pair, list) and len(pair) == 2):
                raise ValueError(f"{where}: alloc entry {pair!r} is not [entry, rank]")
            entry, rank = pair
            if not (isinstance(entry, int) and entry > 0):
                raise ValueError(f"{where}: invalid talent entry {entry!r}")
            if not (isinstance(rank, int) and 1 <= rank <= 5):
                raise ValueError(f"{where}: invalid rank {rank!r} for entry {entry}")
            total += rank
        if "points" in build and build["points"] != total:
            raise ValueError(f"{where}: points={build['points']} but alloc ranks sum to {total}")


def build_document(builds: list[dict], *, source_url: str, site_version: str,
                   fetched_at: str, input_sha256: str, input_name: str) -> dict:
    document = {
        "schemaVersion": 1,
        "generatedAt": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "source": {
            "site": "wowstar.online/talent",
            "url": source_url,
            "siteVersion": site_version,
            "fetchedAt": fetched_at,
            "inputFile": input_name,
            "inputSha256": input_sha256,
            "upstream": "kami-labs.fr/ascension/builds (70 curated builds)",
            "conversion": "alloc [[entry,rank]] is published verbatim; picks repeats it as {entry,rank}",
        },
        "counts": {
            "builds": len(builds),
            "classes": len({build["classSlug"] for build in builds}),
            "specs": len({f"{build['classSlug']}:{build['specId']}" for build in builds}),
        },
        "builds": [],
    }
    for build in builds:
        document["builds"].append({
            "id": build["id"],
            "name": build["name"],
            "classSlug": build["classSlug"],
            "classEn": build.get("classEn", ""),
            "classZh": build.get("classZh", ""),
            "specId": build["specId"],
            "specEn": build.get("specEn", ""),
            "specZh": build.get("specZh", ""),
            "role": build.get("role", ""),
            "roleZh": build.get("roleZh", ""),
            "content": build.get("content", ""),
            "contentZh": build.get("contentZh", ""),
            "tier": build.get("tier", ""),
            "score": build.get("score", ""),
            "points": build.get("points", sum(rank for _, rank in build["alloc"])),
            "source": build["source"],
            "alloc": build["alloc"],
            "picks": [{"entry": entry, "rank": rank} for entry, rank in build["alloc"]],
        })
    return document


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--input", type=Path, required=True, help="downloaded builds.js")
    parser.add_argument("--output", type=Path, required=True, help="reference JSON to write")
    parser.add_argument("--source-url", required=True)
    parser.add_argument("--site-version", required=True, help="?v= value of the downloaded asset")
    parser.add_argument("--fetched-at", required=True, help="download date, YYYY-MM-DD")
    args = parser.parse_args()
    try:
        builds, _ = load_published(args.input)
        validate(builds)
        sha256 = hashlib.sha256(args.input.read_bytes()).hexdigest()
        document = build_document(
            builds, source_url=args.source_url, site_version=args.site_version,
            fetched_at=args.fetched_at, input_sha256=sha256, input_name=args.input.name)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(document, ensure_ascii=False, indent=2) + "\n",
                               encoding="utf-8")
        print(f"WOWSTAR_IMPORT=OK builds={document['counts']['builds']} "
              f"classes={document['counts']['classes']} specs={document['counts']['specs']} "
              f"sha256={sha256}")
        print(f"output={args.output}")
        return 0
    except (OSError, ValueError, json.JSONDecodeError) as exc:
        print(f"WOWSTAR_IMPORT=FAIL: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
