#!/usr/bin/env python3
"""Factory enrollment and upgrade checks with OS_FIRST_USE_PASSWORD enabled."""

import argparse
import hashlib
import json
from pathlib import Path
import shutil
import tempfile
import urllib.parse
import urllib.request

from api_contract import DemoServer, PASSWORD_HASH, MAX_SOPTS_SIZE


def assert_pending(server, previous=PASSWORD_HASH):
    version = server.get_json("jo")["fwv"]
    for password in (previous, PASSWORD_HASH, ""):
        assert server.get_json("jo", {"pw": password}) == {"fwv": version}
    with urllib.request.urlopen(f"http://127.0.0.1:{server.port}/jo") as response:
        assert json.load(response) == {"fwv": version, "post": 1, "password_required": 1}
    data = Path(server.temp_dir.name)
    assert (data / "done.dat").exists()
    pending = (data / "sopts.dat").read_bytes()[:MAX_SOPTS_SIZE].split(b"\0", 1)[0]
    assert pending.startswith(b"!pending:") and len(pending) == 41
    assert server.get_json("jo", {"pw": pending.decode()}) == {"fwv": version}
    return pending


def claim(server, password):
    log = (Path(server.temp_dir.name) / "server.log").read_text()
    code = next(line.split(": ", 1)[1] for line in log.splitlines()
                if line.startswith("OpenSprinkler setup code: "))
    payload = urllib.parse.urlencode({"code": code, "npw": password, "cpw": password}).encode()
    with urllib.request.urlopen(f"http://127.0.0.1:{server.port}/claim", data=payload) as response:
        assert json.load(response) == {"result": 1, "item": ""}
    digest = hashlib.md5(password.encode()).hexdigest()
    assert server.get_json("jo", {"pw": digest})["ipas"] == 0
    return digest


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", default="./OpenSprinkler")
    parser.add_argument("--port", type=int, default=18080)
    parser.add_argument("--check-ap-selection", action="store_true")
    args = parser.parse_args()
    binary = Path(args.binary).resolve()
    with tempfile.TemporaryDirectory(prefix="os-first-use-factory-") as directory:
        seed = Path(directory)
        with DemoServer(binary, args.port) as server:
            marker = assert_pending(server)
            digest = claim(server, "factory password 123")
            if args.check_ap_selection:
                assert server.get_json("jo", {"pw": digest})["apsel"] == 1
            shutil.copytree(server.temp_dir.name, seed, dirs_exist_ok=True)
        options = seed / "iopts.dat"
        with options.open("r+b") as f:
            f.seek(40)  # IOPT_FW_MINOR
            f.write(bytes([7]))
            if args.check_ap_selection:
                f.truncate(options.stat().st_size - 1)  # Pre-selection layout.
        with DemoServer(binary, args.port, seed) as server:
            # An upgrade within 2.2.1 may change the minor build number, but
            # must not require another claim or revert the password.
            assert server.get_json("jo", {"pw": digest})["ipas"] == 0
            assert server.get_json("jo") == {"fwv": 221}
            if args.check_ap_selection:
                assert server.get_json("jo", {"pw": digest})["apsel"] == 1
                assert server.get_json("co", {"pw": digest, "apsel": 0})["result"] == 1
                assert server.get_json("jo", {"pw": digest})["apsel"] == 0
                assert server.get_json("co", {"pw": digest, "apsel": 2})["result"] != 1
                shutil.copytree(server.temp_dir.name, seed, dirs_exist_ok=True)
        if args.check_ap_selection:
            with DemoServer(binary, args.port, seed) as server:
                assert server.get_json("jo", {"pw": digest})["apsel"] == 0
            print("PASS AP selection factory default, upgrade default, validation and persistence")
        with options.open("r+b") as f:
            f.write(bytes([220]))
        with DemoServer(binary, args.port, seed) as server:
            assert assert_pending(server, digest) != marker
        # Factory reset without version change also requires enrollment.
        (seed / "done.dat").unlink()
        with options.open("r+b") as f:
            f.write(bytes([221]))
        with DemoServer(binary, args.port, seed) as server:
            assert assert_pending(server, digest) != marker
        # Previously shipped stock and owner installations are indistinguishable.
        (seed / "done.dat").write_bytes(b"\x01")
        with (seed / "sopts.dat").open("r+b") as f:
            f.write(PASSWORD_HASH.encode() + b"\0")
        with DemoServer(binary, args.port, seed) as server:
            assert server.get_json("jo")["ipas"] == 0
    print("PASS blank factory, same-version upgrade, dotted upgrade, reset, legacy default migration")


if __name__ == "__main__":
    main()
