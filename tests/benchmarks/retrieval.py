"""Compare fixture retrieval on a physical ESP Brain and a host SQLite index."""

import argparse
import hashlib
import json
import secrets
import sqlite3
import statistics
import sys
import time
from pathlib import Path

import serial

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "hardware"))
from context_checkpoint import response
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
    return {
        "queries": len(observations),
        "top1_accuracy": sum(rank == 1 for rank in ranks) / len(ranks),
        "mean_reciprocal_rank": round(sum(1 / rank for rank in ranks if rank) / len(ranks), 4),
        "median_ms": round(statistics.median(ms for ms, _, _, _ in observations), 2),
        "median_bytes": round(statistics.median(size for _, size, _, _ in observations), 1),
    }


def host_baselines(bodies):
    database = sqlite3.connect(":memory:")
    database.execute("create virtual table knowledge using fts5(name unindexed, body)")
    database.executemany("insert into knowledge values (?, ?)", bodies.items())
    output = {"host_sqlite": [], "manual_usb_catalog": []}
    for keyword, terms, expected in QUERIES:
        started = time.perf_counter_ns()
        # This indexes the same corpus and uses a multi-term BM25 query.
        rows = database.execute("select name, body from knowledge where knowledge match ? order by rank limit 6",
                                (" OR ".join(terms),)).fetchall()
        output["host_sqlite"].append(((time.perf_counter_ns() - started) / 1e6,
                                      sum(len(body) for _, body in rows), [name for name, _ in rows], expected))
        started = time.perf_counter_ns()
        # Approximate opening matching reports from a simple exported directory.
        files = [(name, body) for name, body in bodies.items() if keyword in body.lower()]
        output["manual_usb_catalog"].append(((time.perf_counter_ns() - started) / 1e6,
                                              sum(len(body) for _, body in files),
                                              [name for name, _ in files], expected))
    database.close()
    return output


def device(port):
    project = "retrieval-bench"
    run = secrets.token_hex(4)
    topic = "fixture-" + run
    user = "retrieval-reader"
    token = secrets.token_hex(32)
    ids = {}
    bodies = {name: text + f" Fixture {run}." for name, text in REPORTS.items()}
    for name, body in bodies.items():
        data = body.encode()
        identity = upload(port, f"inbox-add {project} {topic} fixture {run}-{name} - 2026-12-07 "
                          f"{len(data)} Synthetic {name}", data, b"INBOX")
        ids[identity] = name
    # A stronger foreign match must remain invisible even in the wider scan.
    foreign = b"relay journal relay journal relay journal"
    forbidden = upload(port, f"inbox-add foreign-bench {topic} fixture {run} - 2026-12-07 "
                       f"{len(foreign)} Foreign", foreign, b"INBOX")
    digest = hashlib.sha256(token.encode()).hexdigest()
    send(port, f"client-grant {user} {project} read {digest}")
    expect(port, f"CLIENT_GRANTED {user}".encode())
    observations = {"device_keyword": [], "device_hybrid": []}
    try:
        for keyword, terms, expected in QUERIES:
            for mode, command, query in (
                ("device_keyword", "client-context", keyword), ("device_hybrid", "client-hybrid", "+".join(terms)),
            ):
                started = time.perf_counter_ns()
                send(port, f"{command} {user} {token} {project} {topic} {query} json 2048 current")
                package = response(port, b"CONTEXT")
                elapsed = (time.perf_counter_ns() - started) / 1e6
                sources = [item["id"] for item in json.loads(package)["sources"]]
                if forbidden in sources:
                    raise RuntimeError("A foreign project appeared in compiled context")
                labels = [ids.get(identity, "previous-fixture") for identity in sources]
                observations[mode].append((elapsed, len(package), labels, expected))
    finally:
        send(port, f"client-revoke {user}")
        expect(port, f"CLIENT_REVOKED {user}".encode())
    return observations | host_baselines(bodies)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    args = parser.parse_args()
    port = serial.Serial(baudrate=115200, timeout=0.25, write_timeout=3)
    port.port = args.port
    port.dtr = port.rts = False
    with port:
        reset(port)
        expect(port, b"usb_storage: READY")
        try:
            results = device(port)
        finally:
            send(port, "eject")
            expect(port, b"EJECTED safe to remove")
    print(json.dumps({name: metrics(observations) for name, observations in results.items()}, indent=2))


if __name__ == "__main__":
    main()
