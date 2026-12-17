"""Exercise SMTP backpressure with a local Demo and a silent TLS peer."""
import json
from pathlib import Path
import socket
import time

from api_contract import DemoServer


def wait_for(server, predicate, timeout):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        stats = server.get_json("db")["smtp"]
        if predicate(stats):
            return stats
        time.sleep(0.1)
    raise AssertionError(stats)


with DemoServer(Path("./OpenSprinkler").resolve(), 18080) as demo, socket.socket() as listener:
    listener.bind(("127.0.0.1", 0))
    listener.listen()
    listener.settimeout(5)
    config = dict(en=1, host="127.0.0.1", port=listener.getsockname()[1],
                  user="test@example.invalid", recipient="unused@example.invalid")
    config["pass"] = "demo"
    assert demo.get_json("co", dict(ife=32, ife2=1, email=json.dumps(config)[1:-1]))["result"] == 1
    for sid in range(5):
        assert demo.get_json("cm", dict(sid=sid, en=1, t=2))["result"] == 1
    with listener.accept()[0] as peer:
        peer.settimeout(3)
        assert peer.recv(6, socket.MSG_WAITALL)[:2] == b"\x16\x03"
        stats = wait_for(demo, lambda s: s["dropped"] > 0, 24)
        print("Full:", stats)
        assert stats["active"] == 1 and stats["pending"] == 8
        config["recipient"] = "new@example.invalid"
        assert demo.get_json("co", dict(email=json.dumps(config)[1:-1]))["result"] == 1
        stats = wait_for(demo, lambda s: s["pending"] == 0, 2)
        assert stats["dropped"] == 9, stats
    stats = wait_for(demo, lambda s: s["active"] == 0, 3)
    assert stats["failed"] == 1 and stats["sent"] == 0, stats
    print("Released:", stats)
