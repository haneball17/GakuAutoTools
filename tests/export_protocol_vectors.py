#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Sanitize and package protocol vectors exported by test_gaku_autotools.exe.

This script uses Python stdlib only and has zero dependency on Hiro.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import re
import subprocess
import sys
from pathlib import Path
from typing import Any

SERIALIZER_FILES = [
    "src/GakuAutoToolsPlugin.cpp",
    "src/Il2CppUiProbe.hpp",
    "src/JsonWriter.hpp",
    "src/DesktopUiPanel.hpp",
]

REDACTION_RULES = {
    "pid": "<REDACTED_PID>",
    "processStartTime": "<REDACTED_FILETIME>",
    "port": 17199,
    "windowGuard.unityHwnd": "<REDACTED_HWND>",
    "windowGuard.panelHwnd": "<REDACTED_HWND>",
    "windowGuard.consoleHwnd": "<REDACTED_HWND>",
    "windowGuard.styleEnsureCount": 0,
    "windowGuard.taskbarEnsureCount": 0,
    "windowGuard.blockedFocusSteals": 0,
    "windowGuard.bottomPushCount": 0,
    "audioMute.sessionsUpdated": 0,
    "agent.inFlight": 0,
    "agent.totalRequests": 0,
    "agent.failedRequests": 0,
    "agent.lastElapsedMs": 0,
    "paths.gameRoot": "<REDACTED_PATH>",
    "paths.localRoot": "<REDACTED_PATH>",
    "paths.pluginsRoot": "<REDACTED_PATH>",
    "ticks_in_status": 0,
}


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    return sha256_bytes(path.read_bytes())


def canonical_json_bytes(obj: Any) -> bytes:
    text = json.dumps(obj, ensure_ascii=False, sort_keys=True, separators=(",", ":"))
    return text.encode("utf-8")


def sanitize_headers(headers_raw: str) -> dict[str, str]:
    result: dict[str, str] = {}
    for line in headers_raw.splitlines():
        if ":" not in line:
            continue
        k, v = line.split(":", 1)
        result[k.strip()] = v.strip()
    return result


def sanitize_payload(sample_id: str, path: str, body_obj: Any, redactions_applied: list[str]) -> Any:
    if not isinstance(body_obj, dict):
        return body_obj
    out = dict(body_obj)

    if "pid" in out and isinstance(out["pid"], int):
        out["pid"] = REDACTION_RULES["pid"]
        redactions_applied.append("pid")
    if "processStartTime" in out and isinstance(out["processStartTime"], str):
        out["processStartTime"] = REDACTION_RULES["processStartTime"]
        redactions_applied.append("processStartTime")
    if path == "/status" or path == "/health":
        if "port" in out and isinstance(out["port"], int):
            out["port"] = REDACTION_RULES["port"]
            redactions_applied.append("port")
        if "ticks" in out and isinstance(out["ticks"], int):
            out["ticks"] = REDACTION_RULES["ticks_in_status"]
            redactions_applied.append("ticks_in_status")
    if isinstance(out.get("windowGuard"), dict):
        wg = dict(out["windowGuard"])
        for field in ("unityHwnd", "panelHwnd", "consoleHwnd"):
            if field in wg and wg[field]:
                wg[field] = REDACTION_RULES[f"windowGuard.{field}"]
                redactions_applied.append(f"windowGuard.{field}")
        for field in ("styleEnsureCount", "taskbarEnsureCount", "blockedFocusSteals", "bottomPushCount"):
            if field in wg:
                wg[field] = REDACTION_RULES[f"windowGuard.{field}"]
                redactions_applied.append(f"windowGuard.{field}")
        out["windowGuard"] = wg
    if isinstance(out.get("audioMute"), dict):
        am = dict(out["audioMute"])
        if "sessionsUpdated" in am:
            am["sessionsUpdated"] = REDACTION_RULES["audioMute.sessionsUpdated"]
            redactions_applied.append("audioMute.sessionsUpdated")
        out["audioMute"] = am
    if isinstance(out.get("agent"), dict):
        ag = dict(out["agent"])
        for field in ("inFlight", "totalRequests", "failedRequests", "lastElapsedMs"):
            if field in ag:
                ag[field] = REDACTION_RULES[f"agent.{field}"]
                redactions_applied.append(f"agent.{field}")
        out["agent"] = ag
    if isinstance(out.get("paths"), dict):
        ps = dict(out["paths"])
        for field in ("gameRoot", "localRoot", "pluginsRoot"):
            if field in ps and ps[field]:
                ps[field] = REDACTION_RULES[f"paths.{field}"]
                redactions_applied.append(f"paths.{field}")
        out["paths"] = ps
    if sample_id == "bound_graceful_exit.ok" and "postedWindows" in out:
        out["postedWindows"] = 1
        redactions_applied.append("postedWindows")
    return out


def percentile_p90(values: list[int | float]) -> float:
    if not values:
        return 0.0
    ordered = sorted(float(v) for v in values)
    idx = max(0, min(len(ordered) - 1, math.ceil(0.90 * len(ordered)) - 1))
    return ordered[idx]


def git_head_sha(repo_root: Path) -> str:
    proc = subprocess.run(
        ["git", "-C", str(repo_root), "rev-parse", "HEAD"],
        capture_output=True,
        text=True,
        check=True,
    )
    return proc.stdout.strip()


def run_exporter(repo_root: Path, exe_path: Path, raw_out: Path, perf_runs: int) -> None:
    env = os.environ.copy()
    env.pop("PYTHONPATH", None)
    cmd = [str(exe_path), "--export-vectors", str(raw_out), "--perf-runs", str(perf_runs)]
    proc = subprocess.run(cmd, cwd=str(repo_root), env=env, capture_output=True, text=True)
    if proc.returncode != 0:
        sys.stderr.write(proc.stdout + "\n" + proc.stderr + "\n")
        raise RuntimeError(f"test_gaku_autotools.exe failed with exit code {proc.returncode}")


def main() -> int:
    parser = argparse.ArgumentParser(description="Export sanitized GakuAutoTools protocol vectors.")
    parser.add_argument("--repo-root", type=Path, default=Path(__file__).resolve().parent.parent)
    parser.add_argument("--exe", type=Path, default=None)
    parser.add_argument("--out-dir", type=Path, required=True)
    parser.add_argument("--perf-runs", type=int, default=20)
    args = parser.parse_args()

    repo_root = args.repo_root.resolve()
    exe_path = (args.exe or (repo_root / "build" / "tests" / "test_gaku_autotools.exe")).resolve()
    dll_path = (repo_root / "build" / "native" / "GakuAutoTools.dll").resolve()
    out_dir = args.out_dir.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    if not exe_path.is_file():
        raise FileNotFoundError(f"Test exporter executable not found: {exe_path}")
    if not dll_path.is_file():
        raise FileNotFoundError(f"Production DLL not found: {dll_path}")

    raw_path = out_dir / "_raw_export.tmp.json"
    try:
        run_exporter(repo_root, exe_path, raw_path, args.perf_runs)
        raw_data = json.loads(raw_path.read_text(encoding="utf-8"))
    finally:
        if raw_path.exists():
            raw_path.unlink()

    sanitized_samples: list[dict[str, Any]] = []
    declared_capabilities: list[str] = []
    cap_coverage: dict[str, set[str]] = {}

    for item in raw_data["samples"]:
        sample_id = item["id"]
        capability = item["capability"]
        polarity = item["polarity"]
        path = item["path"]
        raw_body = item["rawBody"]
        parsed_body: Any = json.loads(raw_body)
        redactions_applied: list[str] = []
        sanitized_body = sanitize_payload(sample_id, path, parsed_body, redactions_applied)

        if sample_id == "status.ok" and isinstance(sanitized_body, dict):
            declared_capabilities = list(sanitized_body.get("capabilities", []))

        cap_coverage.setdefault(capability, set()).add(polarity)

        entry: dict[str, Any] = {
            "id": sample_id,
            "capability": capability,
            "polarity": polarity,
            "producer": item["producer"],
            "method": item["method"],
            "path": path,
            "requestBody": item["requestBody"],
            "httpStatus": item["httpStatus"],
            "body": sanitized_body,
            "redactions": sorted(set(redactions_applied)),
        }
        if item.get("headers"):
            entry["headers"] = sanitize_headers(item["headers"])
        sanitized_samples.append(entry)

    if not declared_capabilities:
        raise RuntimeError("No capabilities declared in status.ok sample")

    missing_coverage = []
    for cap in declared_capabilities:
        pols = cap_coverage.get(cap, set())
        if "positive" not in pols or "rejection" not in pols:
            missing_coverage.append((cap, sorted(pols)))
    if missing_coverage:
        raise RuntimeError(f"Capabilities missing positive/rejection coverage: {missing_coverage}")

    bundle = {
        "schema": "gaku.autotools.protocol_vectors.v1",
        "protocolVersion": "v1",
        "plugin": "gaku.autotools",
        "pluginVersion": raw_data["pluginVersion"],
        "declaredCapabilities": declared_capabilities,
        "redactionRules": REDACTION_RULES,
        "samples": sanitized_samples,
    }

    canonical_bytes = canonical_json_bytes(bundle)
    canonical_digest = sha256_bytes(canonical_bytes)

    bundle_path = out_dir / "gaku_protocol_vectors.json"
    bundle_path.write_text(
        json.dumps(bundle, ensure_ascii=False, sort_keys=True, indent=2) + "\n",
        encoding="utf-8",
        newline="\n",
    )

    serializer_digests = {}
    for rel in SERIALIZER_FILES:
        serializer_digests[rel] = sha256_file(repo_root / rel)

    perf_raw = raw_data.get("perf", {})
    snap_us = perf_raw.get("uiSnapshotToJsonUs", [])
    status_us = perf_raw.get("statusHttpLoopbackUs", [])

    manifest = {
        "schema": "gaku.autotools.protocol_vectors.manifest.v1",
        "sourceSha": git_head_sha(repo_root),
        "protocolVersion": "v1",
        "pluginVersion": raw_data["pluginVersion"],
        "bundleFile": bundle_path.name,
        "bundleFileSha256": sha256_file(bundle_path),
        "canonicalBundleSha256": canonical_digest,
        "serializerDigests": serializer_digests,
        "dllSha256": sha256_file(dll_path),
        "declaredCapabilities": declared_capabilities,
        "capabilityCoverage": {cap: sorted(cap_coverage[cap]) for cap in declared_capabilities},
        "sampleCount": len(sanitized_samples),
        "generatorCommand": f"python tests/export_protocol_vectors.py --out-dir <out_dir> --perf-runs {args.perf_runs}",
        "hiroOnPath": False,
        "perf": {
            "warmupRuns": perf_raw.get("warmupRuns", 0),
            "measuredRuns": perf_raw.get("measuredRuns", 0),
            "uiSnapshotToJsonP90Us": percentile_p90(snap_us),
            "uiSnapshotToJsonMedianUs": sorted(snap_us)[len(snap_us) // 2] if snap_us else 0,
            "statusHttpLoopbackP90Us": percentile_p90(status_us),
            "statusHttpLoopbackMedianUs": sorted(status_us)[len(status_us) // 2] if status_us else 0,
        },
    }

    manifest_path = out_dir / "manifest.json"
    manifest_path.write_text(
        json.dumps(manifest, ensure_ascii=False, sort_keys=True, indent=2) + "\n",
        encoding="utf-8",
        newline="\n",
    )

    print(f"CANONICAL_SHA256={canonical_digest}")
    print(f"BUNDLE_PATH={bundle_path}")
    print(f"MANIFEST_PATH={manifest_path}")
    print(f"SAMPLE_COUNT={len(sanitized_samples)}")
    print(f"DECLARED_CAPABILITIES={len(declared_capabilities)}")
    print(f"UI_SNAPSHOT_TO_JSON_P90_US={manifest['perf']['uiSnapshotToJsonP90Us']}")
    print(f"STATUS_HTTP_LOOPBACK_P90_US={manifest['perf']['statusHttpLoopbackP90Us']}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
