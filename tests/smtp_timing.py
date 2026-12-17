"""Optional Demo timing test. No real credentials, mail delivery or hardware."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import socket
import threading
import time

from api_contract import DemoServer


def exercise(server, duration, deadline):
    started = threading.Event()
    release = threading.Event()

    with socket.socket() as listener, ThreadPoolExecutor(max_workers=1) as worker:
        listener.bind(("127.0.0.1", 0))
        listener.listen()
        listener.settimeout(duration + 10)

        def stall():
            # Hold the TLS handshake until the controller should have stopped.
            conn, _ = listener.accept()
            with conn:
                conn.settimeout(3)
                header = conn.recv(6, socket.MSG_WAITALL)
                assert header[:2] == b"\x16\x03" and header[5:6] == b"\x01", "Expected TLS ClientHello"
                started.set()
                if deadline:
                    begin = time.monotonic()
                    conn.settimeout(35)
                    while conn.recv(4096):
                        pass
                    elapsed = time.monotonic() - begin
                    print(f"Silent TLS peer disconnected after {elapsed:.2f}s")
                    assert 28 <= elapsed <= 33
                    return
                release.wait(duration + 5)

        config = {"en": 1, "host": "127.0.0.1", "port": listener.getsockname()[1],
                  "user": "test@example.invalid", "recipient": "unused@example.invalid", "pass": "demo"}
        options = {"ife": 0, "ife2": 1, "email": json.dumps(config, separators=(",", ":"))[1:-1]}
        assert server.get_json("co", options)["result"] == 1
        assert server.get_json("jo")["ife2"] == 1
        task = worker.submit(stall)
        observed_on = False
        on_at = None
        timed_out = False
        try:
            assert server.get_json("cm", {"sid": 0, "en": 1, "t": duration})["result"] == 1
            start = time.monotonic()
            while time.monotonic() - start < duration + 3:
                try:
                    active = server.get_json("js")["sn"][0]
                except OSError:
                    timed_out = True
                    break
                if active:
                    if not observed_on:
                        on_at = time.monotonic()
                    observed_on = True
                elif observed_on:
                    break
                time.sleep(0.1)
            elapsed = time.monotonic() - start
        finally:
            release.set()
        task.result()
        debug = server.get_json("db")
        assert started.is_set()
        if deadline:
            for _ in range(20):
                if debug["smtp"]["failed"] and not debug["smtp"]["active"]:
                    break
                time.sleep(0.05)
                debug = server.get_json("db")
            assert debug["smtp"]["failed"] == 1 and not debug["smtp"]["active"], debug["smtp"]
        print(f"SMTP started={started.is_set()}, HTTP timeout={timed_out}, "
              f"observed on={observed_on}, elapsed={elapsed:.2f}s, peaks={debug['peak_ms']}")
        assert not timed_out, "HTTP stopped responding while SMTP was waiting"
        assert observed_on and not active and duration - 1 <= elapsed < duration + 3
        print(f"Observed active duration: {start + elapsed - on_at:.2f}s")
        assert abs(start + elapsed - on_at - duration) < 1


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--duration", type=int, choices=(3, 15), default=3)
    parser.add_argument("--deadline", action="store_true", help="Wait for the SMTP worker to abort a silent handshake")
    args = parser.parse_args()
    # Use only the local test build produced by make test-api.
    with DemoServer(Path("./OpenSprinkler").resolve(), 18080) as demo:
        exercise(demo, args.duration, args.deadline)
