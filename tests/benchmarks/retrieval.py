"""Compare fixture retrieval on a physical ESP Brain and a host SQLite index."""

import argparse
import hashlib
import json
import math
import re
import secrets
import sqlite3
import statistics
import sys
import time
from pathlib import Path

import serial

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "hardware"))
from usb_persistence import expect, reset, send
from vault_workflow import upload


REPORTS = {
    "usb": "The nickel relay restored the journal after a simulated reset.",
    "power": "The relay switched the ventilation fan during the synthetic test.",
    "audit": "The journal lists a permission change for the calibration fixture.",
    "fan": "The fan controller reduced the test load during the thermal run.",
    "lens": "The optical measurement fixture recorded a focus change.",
    "date": "The scheduling fixture assigned a date to the review.",
}
QUERIES = (
    ("relay", ("relay", "journal"), {"usb"}),
    ("fan", ("fan", "controller"), {"fan"}),
    ("optical", ("optical", "focus"), {"lens"}),
)


def metrics(observations):
    ranks = [next((i for i, item in enumerate(ids, 1) if item in expected), 0)
             for _, _, ids, expected in observations]
    recalled = [bool(set(ids) & expected) for _, _, ids, expected in observations]
    latencies = sorted(ms for ms, _, _, _ in observations)
    return {
        "queries": len(observations),
        "timeouts": 0,  # A timed-out request aborts the run instead of entering the metrics.
        "top1_accuracy": sum(rank == 1 for rank in ranks) / len(ranks),
        "recall_at_6": sum(recalled) / len(recalled),
        "mean_reciprocal_rank": round(sum(1 / rank for rank in ranks if rank) / len(ranks), 4),
        "median_ms": round(statistics.median(ms for ms, _, _, _ in observations), 2),
        "worst_ms": round(latencies[-1], 2),
        "p95_ms": round(latencies[math.ceil(0.95 * len(latencies)) - 1], 2)
        if len(latencies) >= 20 else None,
        "median_bytes": round(statistics.median(size for _, size, _, _ in observations), 1),
    }


def host_baselines(bodies):
    database = sqlite3.connect(":memory:")
    database.execute("create virtual table knowledge using fts5(name unindexed, body)")
    database.executemany("insert into knowledge values (?, ?)", bodies.items())
    output = {"host_sqlite": [], "manual_usb_catalog": []}
    for keyword, terms, expected in QUERIES:
        started = time.perf_counter_ns()
        rows = database.execute("select name, body from knowledge where knowledge match ? order by rank limit 6",
                                (" OR ".join(terms),)).fetchall()
        output["host_sqlite"].append(((time.perf_counter_ns() - started) / 1e6,
                                      sum(len(body) for _, body in rows), [name for name, _ in rows], expected))
        started = time.perf_counter_ns()
        files = [(name, body) for name, body in bodies.items() if keyword in body.lower()]
        output["manual_usb_catalog"].append(((time.perf_counter_ns() - started) / 1e6,
                                              sum(len(body) for _, body in files),
                                              [name for name, _ in files], expected))
    database.close()
    return output


def profiled_response(port, profiles):
    deadline = time.monotonic() + 25
    while time.monotonic() < deadline:
        line = port.readline()
        if not line:
            continue
        if line.startswith(b"ERR "):
            raise RuntimeError(line.decode().strip())
        if b"RETRIEVAL " in line:
            metrics = {key.decode(): value.decode()
                       for key, value in re.findall(rb"([a-z_]+)=([0-9]+)", line)}
            profiles.append(metrics)
        match = re.search(rb"CLIENT_BODY ([0-9]+)", line)
        if not match:
            continue
        size = int(match.group(1))
        if not 0 < size <= 4096:
            raise RuntimeError("Unexpected context response size")
        data = port.read(size)
        if len(data) != size:
            raise RuntimeError("Incomplete context response")
        expect(port, b"CONTEXT")
        return data
    raise TimeoutError("Missing profiled context response")


def index_status(port):
    send(port, "status")
    deadline = time.monotonic() + 10
    status = None
    while time.monotonic() < deadline:
        line = port.readline().strip()
        if line.startswith(b"SEARCH_INDEX "):
            status = dict(item.split("=", 1) for item in line.decode().split()[1:])
        if line == b"STATE READY" and status is not None:
            return status
    raise TimeoutError("Missing ready index status")


def memory_metrics(port):
    send(port, "metrics")
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        line = port.readline().strip()
        if line.startswith(b"METRICS "):
            return {key.decode(): int(value)
                    for key, value in re.findall(rb"([a-z_]+)=([0-9]+)", line)}
    raise TimeoutError("Missing memory metrics")


def wait_rebuilt(port):
    deadline = time.monotonic() + 600
    last_group = 0
    while time.monotonic() < deadline:
        status = index_status(port)
        if status["status"].startswith("rebuilt"):
            return status
        if status["status"] != "backfilling":
            raise RuntimeError(f"Index rebuild failed: {status}")
        group = int(status["indexed"]) // 100
        if group > last_group:
            last_group = group
            print(f"Rebuild progress: {status}", file=sys.stderr, flush=True)
        time.sleep(0.5)
    raise TimeoutError("Index rebuild did not complete")


def verify_backfill_resume(port):
    deadline = time.monotonic() + 90
    while time.monotonic() < deadline:
        before = index_status(port)
        if before["status"] == "backfilling" and int(before["indexed"]) >= 4:
            break
        if before["status"] != "backfilling":
            raise RuntimeError(f"No running backfill to interrupt: {before}")
        time.sleep(0.2)
    else:
        raise TimeoutError("Backfill has not reached a durable batch")
    send(port, "eject")
    expect(port, b"EJECTED safe to remove")
    reset(port)
    expect(port, b"usb_storage: READY", budget=45)
    deadline = time.monotonic() + 90
    while time.monotonic() < deadline:
        resumed = index_status(port)
        if int(resumed["indexed"]):
            if int(resumed["indexed"]) < int(before["indexed"]):
                raise RuntimeError(f"Backfill restarted before its checkpoint: {before}, {resumed}")
            return {"before_eject": before, "after_reboot": resumed, "completed": wait_rebuilt(port)}
        time.sleep(0.2)
    raise TimeoutError("Backfill made no progress after reboot")


def intake_upload(port, command, body, position, log):
    start = time.monotonic_ns()
    marker = f"BODY {len(body)}".encode()
    phase = "body-ready"
    sample = {"position": position}
    send(port, command)
    deadline = time.monotonic() + 15
    try:
        while time.monotonic() < deadline:
            line = port.readline().strip()
            if line == marker:
                sample["header_ms"] = (time.monotonic_ns() - start) / 1e6
                phase = "receipt"
                port.write(body)
                deadline = time.monotonic() + 15
            elif b"INTAKE " in line or b"INTAKE_IO " in line or b"INTAKE_JOURNAL " in line or b"KEEPER_SLICE " in line:
                prefix = "keeper_" if b"KEEPER_SLICE " in line else ""
                sample.update({prefix + key.decode(): int(value)
                               for key, value in re.findall(rb"([a-z_]+)=(-?[0-9]+)", line)})
            elif line.startswith(b"ERR "):
                raise RuntimeError(line.decode("ascii", errors="replace"))
            elif line.startswith(b"rst:"):
                sample["reset"] = line.decode("ascii", errors="replace")
            else:
                receipt = re.fullmatch(rb"INBOX_(SAVED|REPLAY) ([0-9a-f]{32}) ([0-9a-f]{64}) ([0-9]+)", line)
                if receipt:
                    if receipt[3].decode() != hashlib.sha256(body).hexdigest() or int(receipt[4]) != len(body):
                        raise RuntimeError("Receipt mismatch")
                    sample["outcome"] = receipt[1].decode().lower()
                    return receipt[2].decode()
        raise TimeoutError(f"Upload timed out waiting for {phase}")
    except (RuntimeError, TimeoutError, serial.SerialException) as error:
        sample["error"] = str(error)
        sample["stage"] = phase
        if phase == "receipt" and isinstance(error, TimeoutError):
            # The body has already been sent. A console metrics response shows
            # whether UART and the command task still respond independently
            # of the storage worker.
            try:
                sample["console_after_timeout"] = memory_metrics(port)
            except (TimeoutError, serial.SerialException):
                sample["console_after_timeout"] = None
        raise
    finally:
        sample["host_ms"] = (time.monotonic_ns() - start) / 1e6
        print(json.dumps(sample), file=log, flush=True)


def verified_existing(port, identity, body):
    send(port, f"inbox-read {identity}")
    deadline = time.monotonic() + 12
    expected = body + b"\r\n"
    received = False
    line = bytearray()
    while time.monotonic() < deadline:
        line.extend(port.read_until(b"\n", size=512))
        if not line.endswith(b"\n"):
            if len(line) > 1024:
                raise RuntimeError("Unframed fixture response")
            continue
        current = bytes(line)
        line.clear()
        if current in (expected, body + b"\n"):
            received = True
        elif current.strip() == f"INBOX_READ {identity}".encode():
            if not received:
                raise RuntimeError("Existing fixture bytes differ")
            return True
        elif current.startswith(b"ERR 404 "):
            return False
        elif current.startswith(b"ERR "):
            raise RuntimeError(current.decode("ascii", errors="replace").strip())
    raise TimeoutError("Missing canonical fixture read receipt")


def device(port, records, passes, run, intake_log=None, inspect_existing=False, resume=None, retrieval_only=False):
    project = "retrieval-bench"
    print(f"Synthetic fixture ID: {run}", file=sys.stderr, flush=True)
    topic = "fixture-" + run
    user = "retrieval-reader"
    token = secrets.token_hex(32)
    ids = {}
    profiles = []
    bodies = {name: text + f" Fixture {run}." for name, text in REPORTS.items()}
    for number in range(records - len(bodies)):
        bodies[f"filler-{number}"] = f"Synthetic archive specimen {number} from batch {run}."
    if not retrieval_only:
        for position, (name, body) in enumerate(bodies.items(), 1):
            data = body.encode()
            source = f"{run}-{name}"
            command = f"inbox-add {project} {topic} fixture {source} - 2026-12-07 {len(data)} Synthetic {name}"
            identity = hashlib.sha256(f"{project}:fixture:{source}".encode()).hexdigest()[:32]
            already_verified = resume is not None and resume["fixture_ids"].get(identity) == name
            if already_verified:
                ids[identity] = name
                if intake_log:
                    print(json.dumps({"position": position, "outcome": "prior-verified"}), file=intake_log, flush=True)
                continue
            started = time.monotonic_ns()
            if not inspect_existing or not verified_existing(port, identity, data):
                actual = (intake_upload(port, command, data, position, intake_log) if intake_log
                          else upload(port, command, data, b"INBOX"))
                if actual != identity:
                    raise RuntimeError("Receipt identity mismatch")
            elif intake_log:
                print(json.dumps({"position": position, "outcome": "verified-existing",
                                  "host_ms": (time.monotonic_ns() - started) / 1e6}),
                      file=intake_log, flush=True)
            ids[identity] = name
            if position % 100 == 0:
                print(f"Persisted {position}/{records} synthetic reports", file=sys.stderr, flush=True)
        foreign = b"relay journal relay journal relay journal"
        forbidden = upload(port, f"inbox-add foreign-bench {topic} fixture {run} - 2026-12-07 "
                       f"{len(foreign)} Foreign", foreign, b"INBOX")
        digest = hashlib.sha256(token.encode()).hexdigest()
        send(port, f"client-grant {user} {project} read {digest}")
        expect(port, f"CLIENT_GRANTED {user}".encode())
    else:
        # Retrieval-only mode: reconstruct IDs from known fixture
        for name in bodies:
            source = f"{run}-{name}"
            identity = hashlib.sha256(f"{project}:fixture:{source}".encode()).hexdigest()[:32]
            ids[identity] = name
        # Grant client for existing records
        digest = hashlib.sha256(token.encode()).hexdigest()
        send(port, f"client-grant {user} {project} read {digest}")
        expect(port, f"CLIENT_GRANTED {user}".encode())
        forbidden = None  # No foreign record in retrieval-only
    observations = {f"device_{mode}": [] for mode in ("keyword", "hybrid", "vector", "exact")}
    phases = {"first_after_reboot": [], "warm_repeat": []}
    coverage = None
    memory = {}
    try:
        coverage = wait_rebuilt(port)
        print(f"Completed inbox rebuild: {coverage}", file=sys.stderr, flush=True)
        # Reboot between the completed rebuild and first request. The index is
        # then read again from the attached drive by a fresh firmware process.
        send(port, "eject")
        expect(port, b"EJECTED safe to remove")
        reset(port)
        expect(port, b"usb_storage: READY", budget=45)
        memory["after_reboot"] = memory_metrics(port)
        ids_by_label = {label: identity for identity, label in ids.items()}
        for iteration in range(passes):
            phase = "first_after_reboot" if iteration == 0 else "warm_repeat"
            for keyword, terms, expected in QUERIES:
                exact = "@" + ids_by_label[next(iter(expected))]
                for mode, command, query in (
                    ("device_keyword", "client-context", keyword),
                    ("device_hybrid", "client-hybrid", "+".join(terms)),
                    ("device_vector", "client-vector", "+".join(terms)),
                    ("device_exact", "client-context", exact),
                ):
                    started = time.perf_counter_ns()
                    send(port, f"{command} {user} {token} {project} {topic} {query} json 2048 current")
                    first_profile = len(profiles)
                    try:
                        package = profiled_response(port, profiles)
                    except (RuntimeError, TimeoutError) as error:
                        if intake_log:
                            print(json.dumps({"event": "retrieval_error", "mode": mode, "phase": phase,
                                              "error": str(error), "profiles": profiles[first_profile:]}),
                                  file=intake_log, flush=True)
                        raise
                    elapsed = (time.perf_counter_ns() - started) / 1e6
                    sources = [item["id"] for item in json.loads(package)["sources"]]
                    if forbidden is not None and forbidden in sources:
                        raise RuntimeError("A foreign project appeared in compiled context")
                    labels = [ids.get(identity, "previous-fixture") for identity in sources]
                    observations[mode].append((elapsed, len(package), labels, expected))
                    phases[phase].append({"mode": mode, "keyword": keyword, "ms": round(elapsed, 2)})
                    if elapsed >= 10_000:
                        raise RuntimeError(f"{mode} exceeded the 10 s benchmark deadline in {phase}")
                    if not expected.intersection(labels):
                        raise RuntimeError(f"{mode} missed {expected} in {phase}")
        memory["after_queries"] = memory_metrics(port)
    finally:
        send(port, f"client-revoke {user}")
        expect(port, f"CLIENT_REVOKED {user}".encode())
        if forbidden is not None:
            send(port, f"client-context {user} {token} {project} {topic} relay json 2048 current")
            expect(port, b"ERR 401 invalid client credential")
    scoped_counts = {int(profile["scope_entries"]) for profile in profiles
                     if int(profile.get("index_entries", 0))}
    expected_count = records if not retrieval_only else len(bodies)
    if scoped_counts != {expected_count}:
        raise RuntimeError(f"Persisted scoped index count mismatch after reboot: {scoped_counts}")
    return {"observations": observations | host_baselines(bodies),
            "fixtures": ids, "device_profile": profiles, "coverage": coverage, "phases": phases, "memory": memory}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--records", type=int, default=len(REPORTS))
    parser.add_argument("--run-id", default=None,
                        help="Reuse a logged fixture ID to replay the same canonical uploads")
    parser.add_argument("--resume-report", type=argparse.FileType("r"),
                        help="Reuse verified fixture IDs from a successful report for this same drive and run")
    parser.add_argument("--intake-log", type=argparse.FileType("a"),
                        help="Persist sanitized per-report timing and outcomes as JSON lines")
    parser.add_argument("--inspect-existing", action="store_true",
                        help="Verify existing synthetic fixture bytes by canonical ID before writing")
    parser.add_argument("--passes", type=int, default=2,
                        help="Repeat the three queries in each mode; use at least 7 for p95")
    parser.add_argument("--verify-resume", action="store_true",
                        help="Interrupt a populated inbox rebuild by software eject and reboot")
    parser.add_argument("--retrieval-only", action="store_true",
                        help="Skip intake and run retrieval tests against existing records (requires --run-id)")
    args = parser.parse_args()
    if args.run_id is not None and not re.fullmatch(r"[a-f0-9]{8}", args.run_id):
        parser.error("run ID must contain eight lowercase hexadecimal digits")
    prior = json.load(args.resume_report) if args.resume_report else None
    if prior is not None and (
            not args.run_id or prior.get("run_id") != args.run_id or
            any(prior.get(f"device_{mode}", {}).get("recall_at_6") != 1.0
                for mode in ("keyword", "hybrid", "vector", "exact"))):
        parser.error("resume report must be from a successful run with the same --run-id")
    if args.inspect_existing and not args.run_id:
        parser.error("--inspect-existing requires --run-id")
    if args.retrieval_only and not args.run_id:
        parser.error("--retrieval-only requires --run-id")
    if args.passes < 2:
        parser.error("use at least two passes to measure a reboot series and a warm repeat")
    if args.records < len(REPORTS):
        parser.error("record count is below the fixed fixture size")
    port = serial.Serial(baudrate=115200, timeout=0.25, write_timeout=3)
    port.port = args.port
    port.dtr = port.rts = False
    run = args.run_id or secrets.token_hex(4)
    with port:
        reset(port)
        expect(port, b"usb_storage: READY", budget=45)
        try:
            resume = verify_backfill_resume(port) if args.verify_resume else None
            results = device(port, args.records, args.passes, run, args.intake_log,
                             args.inspect_existing, prior, args.retrieval_only)
        finally:
            # Retry only a queued eject that explicitly expired. Other errors
            # are reported so hardware state can be checked before another run.
            for attempt in range(2):
                send(port, "eject")
                try:
                    expect(port, b"EJECTED safe to remove")
                except RuntimeError as error:
                    if attempt or str(error) != "ERR 408 request expired":
                        raise
                else:
                    break
    report = {name: metrics(observations)
              for name, observations in results["observations"].items()}
    for name, observations in results["observations"].items():
        if name.startswith("device_"):
            report[name + "_cases"] = [
                {"retrieved": retrieved, "expected": sorted(expected)}
                for _, _, retrieved, expected in observations
            ]
    report["run_id"] = run
    report["backfill_resume"] = resume
    report["memory"] = results["memory"]
    report["coverage"] = results["coverage"]
    report["phases"] = results["phases"]
    report["fixture_ids"] = results["fixtures"]
    report["device_profile"] = results["device_profile"]
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
