#!/usr/bin/env python3
"""Smoke-test the public JSON contract against a fresh Demo instance."""

import argparse
import gzip
import hashlib
import http.server
import json
import socket
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path


PASSWORD_HASH = "a6d82bced638de3def1e9bbb4983225c"
MAX_SOPTS_SIZE = 320
IOPT_IGNORE_PASSWORD = 25
SOPT_WEATHER_URL = 3


def require_keys(name, value, keys):
    if not isinstance(value, dict):
        raise AssertionError(f"{name}: expected object, got {type(value).__name__}")
    missing = sorted(set(keys) - set(value))
    if missing:
        raise AssertionError(f"{name}: missing keys: {', '.join(missing)}")


class DemoServer:
    def __init__(self, binary, port, seed=None, env=None):
        self.binary = binary
        self.port = port
        self.temp_dir = None
        self.log_file = None
        self.process = None
        self.seed = seed
        self.env = env

    def __enter__(self):
        with socket.socket() as sock:
            if sock.connect_ex(("127.0.0.1", self.port)) == 0:
                raise RuntimeError(f"port {self.port} is already in use")

        self.temp_dir = tempfile.TemporaryDirectory(prefix="opensprinkler-api-")
        if self.seed:
            shutil.copytree(self.seed, self.temp_dir.name, dirs_exist_ok=True)
        log_path = Path(self.temp_dir.name) / "server.log"
        self.log_file = log_path.open("w+")
        self.process = subprocess.Popen(
            [str(self.binary), "-d", self.temp_dir.name],
            stdout=self.log_file,
            stderr=subprocess.STDOUT,
            env=self.env,
        )

        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            if self.process.poll() is not None:
                break
            try:
                self.get_json("jo")
                return self
            except (OSError, urllib.error.URLError, json.JSONDecodeError):
                time.sleep(0.1)

        self.log_file.flush()
        self.log_file.seek(0)
        output = self.log_file.read()
        self._cleanup()
        raise RuntimeError(f"Demo server did not start on port {self.port}\n{output}")

    def __exit__(self, exc_type, exc_value, traceback):
        self._cleanup()

    def _cleanup(self):
        if self.process and self.process.poll() is None:
            self.process.terminate()
            try:
                self.process.wait(timeout=3)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait()
        if self.log_file:
            self.log_file.close()
        if self.temp_dir:
            self.temp_dir.cleanup()

    def get_json(self, endpoint, params=None):
        query_params = {"pw": PASSWORD_HASH}
        if params:
            query_params.update(params)
        query = urllib.parse.urlencode(query_params)
        url = f"http://127.0.0.1:{self.port}/{endpoint}?{query}"
        with urllib.request.urlopen(url, timeout=3) as response:
            return json.load(response)

    def get_response(self, endpoint, params=None):
        query_params = {"pw": PASSWORD_HASH}
        if params:
            query_params.update(params)
        query = urllib.parse.urlencode(query_params)
        url = f"http://127.0.0.1:{self.port}/{endpoint}?{query}"
        with urllib.request.urlopen(url, timeout=3) as response:
            return response.status, response.headers, response.read()

    def raw_http(self, headers, body_parts=(), shutdown_write=False):
        with socket.create_connection(("127.0.0.1", self.port), timeout=3) as sock:
            sock.settimeout(4)
            sock.sendall(headers)
            for delay, part in body_parts:
                if delay:
                    time.sleep(delay)
                sock.sendall(part)
            if shutdown_write:
                sock.shutdown(socket.SHUT_WR)

            response = bytearray()
            while True:
                try:
                    chunk = sock.recv(4096)
                except ConnectionResetError:
                    break
                if not chunk:
                    break
                response.extend(chunk)
            return bytes(response)

    def set_string_option(self, option_id, value):
        encoded = value.encode("ascii")
        if len(encoded) >= MAX_SOPTS_SIZE:
            raise ValueError("string option is too long")
        path = Path(self.temp_dir.name) / "sopts.dat"
        with path.open("r+b", buffering=0) as options:
            options.seek(option_id * MAX_SOPTS_SIZE)
            options.write(encoded + b"\0" * (MAX_SOPTS_SIZE - len(encoded)))


class WeatherMock:
    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            body = self.server.weather_body.encode("ascii")
            response = (
                b"HTTP/1.0 200 OK\r\n"
                b"Content-Type: text/plain\r\n"
                + f"Content-Length: {len(body)}\r\n".encode("ascii")
                + b"Connection: close\r\n\r\n"
                + body
            )
            # The Linux firmware client performs one blocking read. Send the
            # complete response in one write so this fixture matches that
            # existing transport contract.
            self.connection.sendall(response)
            self.close_connection = True

        def log_message(self, _format, *_args):
            pass

    def __init__(self):
        self.server = http.server.ThreadingHTTPServer(
            ("127.0.0.1", 0), self.Handler
        )
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)

    def __enter__(self):
        self.set_response(100, 0)
        self.thread.start()
        return self

    def __exit__(self, exc_type, exc_value, traceback):
        self.server.shutdown()
        self.server.server_close()
        self.thread.join(timeout=3)

    @property
    def url(self):
        return f"http://127.0.0.1:{self.server.server_port}"

    def set_response(self, scale, restricted):
        self.server.weather_body = (
            f"&errCode=0&scale={scale}&restricted={restricted}"
            '&rawData={"provider":"test"}'
        )


def check_options(data):
    require_keys(
        "/jo",
        data,
        [
            "fwv", "fwm", "tz", "hp0", "hp1", "hwv", "hwt", "ext",
            "sdt", "mas", "mas2", "mas3", "mas4", "mton", "mton2",
            "mton3", "mton4", "mtof", "mtof2", "mtof3", "mtof4", "wl",
            "den", "ipas", "devid", "dim", "uwt", "ntp1", "ntp2", "ntp3",
            "ntp4", "lg", "fpr0", "fpr1", "re", "sar", "ife", "ife2",
            "sn1t", "sn1o", "sn2t", "sn2o", "sn1on", "sn1of", "sn2on",
            "sn2of", "wimod", "reset", "dexp", "mexp", "ms",
        ],
    )
    assert isinstance(data["ms"], list) and len(data["ms"]) == 12
    assert "wss" not in data, "Demo must not advertise unsupported secure cloud"


def check_controller(data):
    require_keys(
        "/jc",
        data,
        [
            "devt", "nbrd", "en", "sn1", "sn2", "rd", "rdst", "sunrise",
            "sunset", "eip", "lwc", "lswc", "lupt", "lrbtc", "lrun", "pq",
            "pt", "nq", "ocs", "otc", "otcs", "mac", "loc", "jsp", "wsp",
            "wto", "ifkey", "mqtt", "wtdata", "wterr", "wtrestr", "dname",
            "email", "wls", "sbits", "bap", "ps", "gpio",
        ],
    )
    assert isinstance(data["lrun"], list) and len(data["lrun"]) == 4
    assert isinstance(data["ps"], list)
    assert "hname" not in data, "Linux uses the operating-system hostname"


def check_stations(data):
    require_keys(
        "/jn",
        data,
        [
            "masop", "masop2", "masop3", "masop4", "ignore_rain",
            "ignore_sn1", "ignore_sn2", "stn_dis", "stn_spe", "stn_grp",
            "stn_bnd", "bmt", "snames", "maxlen",
        ],
    )
    assert len(data["snames"]) == len(data["stn_grp"])
    assert data["bmt"] == 1


def check_programs(data):
    require_keys("/jp", data, ["nprogs", "nboards", "mnp", "mnst", "pnsize", "pd"])
    assert isinstance(data["pd"], list) and data["nprogs"] == len(data["pd"])


def check_sensors(data):
    require_keys("/jsn", data, ["sn", "count"])
    assert isinstance(data["sn"], list) and data["count"] == len(data["sn"])


def check_sensor_definitions(data):
    require_keys("/jsd", data, ["sensors", "units", "enums", "as", "flags"])
    assert all(isinstance(item, list) and len(item) == 4 for item in data["units"])
    assert len(data["units"]) >= 56
    require_keys(
        "/jsd.enums",
        data["enums"],
        ["SensorUnitGroup", "AggregateAction", "WeatherAction"],
    )

    sensor_names = {item.get("n") for item in data["sensors"]}
    expected_names = {
        "Aggregate Sensor",
        "ADS1115 Sensor (simulated)",
        "Weather Sensor",
        "System Internal",
        "Onboard Digital",
    }
    assert expected_names <= sensor_names
    assert len(data["sensors"]) == 6
    assert data["sensors"][5] == {"dis": 1}  # Demo has no onboard ADC
    internal = data["sensors"][3]
    assert internal["n"] == "System Internal"
    metrics = internal["as"][0]
    assert metrics["a"] == "metric" and metrics["d"] == "3"
    assert [item["id"] for item in metrics["o"]] == [3]  # Linux/Demo
    assert metrics["o"][0]["l"] == "CPU Temperature"
    weather = next(item for item in data["sensors"] if item.get("n") == "Weather Sensor")
    assert not weather.get("dis")
    assert len(data["enums"]["WeatherAction"]) == 13
    assert {item.get("a") for item in data["as"]} == {
        "name", "interval", "unit", "min", "max", "type"
    }
    assert [item.get("n") for item in data["flags"]] == [
        "Enabled", "Logging", "Show on Home"
    ]


def check_program_adjustments(data):
    require_keys("/jpa", data, ["jpa", "maxrt"])
    assert isinstance(data["jpa"], list)
    assert isinstance(data["maxrt"], int) and data["maxrt"] > 0


def check_combined(data):
    require_keys(
        "/ja",
        data,
        ["settings", "programs", "options", "status", "stations", "sensors"],
    )
    require_keys("/ja.status", data["status"], ["sn", "bap", "nstations"])
    require_keys("/ja.stations", data["stations"], ["stn_bnd", "bmt"])
    assert data["stations"]["bmt"] == 1
    assert len(data["status"]["sn"]) == data["status"]["nstations"]


def check_request_bodies(server):
    path = "/jo"
    # An overlong URL must not execute even a complete command at its start.
    enabled = server.get_json("jc")["en"]
    url = f"/cv?pw={PASSWORD_HASH}&en={1-enabled}&padding=" + "x" * 8200
    reply = server.raw_http(f"GET {url} HTTP/1.1\r\nHost: localhost\r\n\r\n".encode())
    assert reply.startswith(b"HTTP/1.1 414"), reply[:80]
    assert server.get_json("jc")["en"] == enabled

    def request(content_length):
        return (
            f"POST {path} HTTP/1.1\r\n"
            f"Host: 127.0.0.1\r\n"
            f"Content-Type: application/x-www-form-urlencoded\r\n"
            f"Content-Length: {content_length}\r\n"
            f"Connection: close\r\n\r\n"
        ).encode()

    body = f"pw={PASSWORD_HASH}".encode()
    fragmented = server.raw_http(request(str(len(body))),
        [(0, body[:6]), (0.05, body[6:])])
    assert fragmented.startswith(b"HTTP/1.1 200"), fragmented[:80]
    assert "fwv" in json.loads(fragmented.split(b"\r\n\r\n", 1)[1])
    legacy = server.raw_http(f"POST /jo?pw={PASSWORD_HASH} HTTP/1.1\r\nContent-Length: 0\r\n\r\n".encode())
    assert legacy.startswith(b"HTTP/1.1 200"), legacy[:80]

    malformed = server.raw_http(request("12x"))
    assert malformed.startswith(b"HTTP/1.1 400"), malformed[:80]

    oversized = server.raw_http(request("8193"), shutdown_write=True)
    assert oversized.startswith(b"HTTP/1.1 413"), oversized[:80]

    truncated = server.raw_http(
        request("6"),
        [(0, b"abc")],
        shutdown_write=True,
    )
    assert truncated.startswith(b"HTTP/1.1 408"), truncated[:80]
    def form(path, body, status=200, media="application/x-www-form-urlencoded", extra=""):
        headers = (f"POST {path} HTTP/1.1\r\nHost: localhost\r\nContent-Type: {media}\r\n"
                   f"Content-Length: {len(body)}\r\n{extra}\r\n").encode()
        reply = server.raw_http(headers, [(0, body)])
        assert reply.startswith(f"HTTP/1.1 {status}".encode()), reply[:120]
        if status == 200:
            return json.loads(reply.split(b"\r\n\r\n", 1)[1])

    assert server.get_json("jc")["post"] == 1
    prefix = f"pw={PASSWORD_HASH}&en={1-enabled}".encode()
    for invalid in (b"&en=0", b"&%65n=0", b"&unused=%00", b"&unused=%Q0",
                    b"&unused", b"&unused=" + b"x"*320):
        form("/cv", prefix + invalid, 400)
        assert server.get_json("jc")["en"] == enabled
    form("/cv?en=0", prefix, 400)
    form("/cv", prefix, 415, media="application/json")
    form("/cv", prefix, 400, extra="Content-Length: 0\r\n")
    form("/cv", prefix, 400, extra="Transfer-Encoding: chunked\r\n")
    assert server.get_json("jc")["en"] == enabled
    assert form("/cv", prefix)["result"] == 1
    assert server.get_json("jc")["en"] == 1-enabled
    assert form("/cv", f"pw={PASSWORD_HASH}&en={enabled}".encode())["result"] == 1
    original = server.get_json("jc")["dname"]
    assert form("/co", urllib.parse.urlencode(dict(pw=PASSWORD_HASH,dname="POST + & = test")).encode())["result"] == 1
    assert server.get_json("jc")["dname"] == "POST + & = test"
    assert server.get_json("co", {"dname": original or "OpenSprinkler"})["result"] == 1
    # 72 long durations exceed the old 320-byte scratch buffer even before URL encoding.
    assert server.get_json("co", {"ext": 8})["result"] == 1
    program = [65, 127, 0, [0, -1, -1, -1], [64800] * 72]
    values = dict(pw=PASSWORD_HASH, pid=-1, name="POST long program", v=json.dumps(program, separators=(",", ":")))
    assert form("/cp", urllib.parse.urlencode(values).encode())["result"] == 1
    saved = server.get_json("jp")
    assert saved["pd"][-1][4] == [64800]*72
    for malformed in ("[1", "[65,127,0,[0,-1,-1,-1],[0", "[65,127,0,[0,-1,-1,-1],[oops]]"):
        values["v"] = malformed
        assert form("/cp", urllib.parse.urlencode(values).encode())["result"] != 1
        assert server.get_json("jp")["nprogs"] == saved["nprogs"]
    assert form("/cr", urllib.parse.urlencode(dict(pw=PASSWORD_HASH, t=json.dumps([64800]*72), qo=0)).encode())["result"] == 1
    assert server.get_json("jc")["nq"] == 72
    assert server.get_json("cv", {"rsn": 1})["result"] == 1
    # Legacy HA creates eight durations even on a larger system and sends
    # trailing metadata when editing data obtained from /jp.
    assert server.get_json("co", {"ext": 1})["result"] == 1
    for durations, tail in [([12,34], []), ([13]*8, []), ([14]*8, [{}])]:
        packed = [65,127,0,[0,-1,-1,-1],durations] + tail
        params = dict(pid=-1, name="Legacy client", v=json.dumps(packed,separators=(",",":")))
        assert server.get_json("cp",params)["result"] == 1
        assert server.get_json("jp")["pd"][-1][4] == durations + [0]*(16-len(durations))
        params["pid"] = server.get_json("jp")["nprogs"]-1
        assert form("/cp", urllib.parse.urlencode(dict(params,pw=PASSWORD_HASH)).encode())["result"] == 1
    # Names must have the same legacy truncation semantics by either method.
    for name in ("x"*32, "Gem\u00fcsebeet hinten im Garten S\u00fcd"):
        params["name"] = name
        assert server.get_json("cp",params)["result"] == 1
        get_saved = server.get_json("jp")["pd"][-1]
        assert form("/cp", urllib.parse.urlencode(dict(params,pw=PASSWORD_HASH)).encode())["result"] == 1
        assert server.get_json("jp")["pd"][-1] == get_saved
    station = "Station " + "x"*30
    assert server.get_json("cs", {"s0":station})["result"] == 1
    names = server.get_json("jn")["snames"]
    assert form("/cs", urllib.parse.urlencode(dict(pw=PASSWORD_HASH,s0=station,s1="Second")).encode())["result"] == 1
    assert server.get_json("jn")["snames"][:2] == [names[0],"Second"]
    # POST accepts a backup from a 200-zone Linux controller on smaller hardware.
    params["v"] = json.dumps([65,127,0,[0,-1,-1,-1],[64800]*200],separators=(",",":"))
    assert form("/cp", urllib.parse.urlencode(dict(params,pw=PASSWORD_HASH)).encode())["result"] == 1
    assert server.get_json("jp")["pd"][-1][4] == [64800]*16
    print("PASS HTTP request body handling")


def check_password_discovery(server):
    def read(target, body=None):
        headers = f"{'GET' if body is None else 'POST'} {target} HTTP/1.1\r\nHost: localhost\r\n"
        if body is not None:
            headers += f"Content-Type: application/x-www-form-urlencoded\r\nContent-Length: {len(body)}\r\n"
        response = server.raw_http((headers+"\r\n").encode(), [(0, body)] if body is not None else ())
        assert response.startswith(b"HTTP/1.1 200"), response[:80]
        return json.loads(response.split(b"\r\n\r\n", 1)[1])

    version = server.get_json("jo")["fwv"]
    for endpoint in ("/jo", "/ja"):
        assert read(endpoint) == {"fwv": version, "post": 1}
        assert read(endpoint+"?pw=bad") == {"fwv": version}
        assert read(endpoint+"?pw=") == {"fwv": version}
        assert read(endpoint, b"pw=bad") == {"fwv": version}
        assert read(endpoint, b"pw=") == {"fwv": version}
    assert read("/jo", f"pw={PASSWORD_HASH}".encode())["post"] == 1
    # An interrupted reset or damaged password slot must not make an empty
    # supplied password a valid credential.
    server.set_string_option(0, "")
    try:
        for endpoint in ("/jo", "/ja"):
            assert read(endpoint+"?pw=") == {"fwv": version}
            assert read(endpoint, b"pw=") == {"fwv": version}
            assert read(endpoint+"?pw="+PASSWORD_HASH) == {"fwv": version}
    finally:
        server.set_string_option(0, PASSWORD_HASH)
    print("PASS unauthenticated discovery preserves legacy wrong-password reply")


def check_ownership(binary, port):
    with tempfile.TemporaryDirectory(prefix="opensprinkler-ownership-") as directory:
        seed = Path(directory)
        with DemoServer(binary, port) as server:
            shutil.copytree(server.temp_dir.name, seed, dirs_exist_ok=True)
        # Simulate an upgraded controller with a previously enabled bypass.
        options = seed / "iopts.dat"
        with options.open("r+b") as f:
            f.seek(IOPT_IGNORE_PASSWORD)
            f.write(b"\x01")
        with DemoServer(binary, port, seed) as server:
            assert server.get_json("jo", {"pw": "bad"})["ipas"] == 1
            assert server.get_json("co", {"ipas": 0})["result"] == 1
            assert server.get_json("co", {"ipas": 1, "wl": 87})["result"] == 1
            saved = server.get_json("jo")
            assert saved["ipas"] == 0 and saved["wl"] == 87
        # Pending state must override even a stale stored bypass.
        marker = "!pending:" + "d" * 32
        with (seed / "sopts.dat").open("r+b") as f:
            f.write(marker.encode() + b"\0")
        with DemoServer(binary, port, seed) as server:
            version = server.get_json("jo")["fwv"]
            assert server.get_json("jo") == {"fwv": version}
            for password in ("", marker, "bad"):
                assert server.get_json("jo", {"pw": password}) == {"fwv": version}
            assert server.get_json("co", {"ipas": 1})["result"] == 2
            assert server.get_json("db")["result"] == 2
            # App discovery must distinguish first-use from a bad password
            # without changing the legacy /jc unauthorized response.
            required = {"fwv": version, "post": 1, "password_required": 1}
            for endpoint in ("jo", "ja", "jc"):
                url = f"http://127.0.0.1:{port}/{endpoint}"
                denied = {"result": 2, "item": ""} if endpoint == "jc" else {"fwv": version}
                with urllib.request.urlopen(url) as response:
                    assert json.load(response) == (denied if endpoint == "jc" else required)
                for password in ("", PASSWORD_HASH, marker):
                    params = urllib.parse.urlencode({"pw": password})
                    with urllib.request.urlopen(url + "?" + params) as response:
                        assert json.load(response) == denied
                    with urllib.request.urlopen(url, data=params.encode()) as response:
                        assert json.load(response) == denied
            with urllib.request.urlopen(f"http://127.0.0.1:{port}/") as response:
                page = gzip.decompress(response.read())
                assert b"Set your OpenSprinkler password" in page
            log = (Path(server.temp_dir.name) / "server.log").read_text()
            code = next(line.split(": ", 1)[1] for line in log.splitlines()
                        if line.startswith("OpenSprinkler setup code: "))
            assert len(code) == 8 and code.encode() not in page
            password = "test password 123!"

            def claim(payload):
                data = urllib.parse.urlencode(payload).encode()
                with urllib.request.urlopen(f"http://127.0.0.1:{port}/claim", data=data) as response:
                    return json.load(response)["result"]

            assert claim({"code": "00000000", "npw": password, "cpw": password}) == 2
            assert claim({"code": code, "npw": password, "cpw": password}) == 2
            time.sleep(1.1)
            assert claim({"code": code, "npw": "short", "cpw": "short"}) == 17
            time.sleep(1.1)
            assert claim({"code": code, "npw": password, "cpw": "different123"}) == 3
            time.sleep(1.1)
            assert claim({"code": code, "npw": password, "cpw": password}) == 1
            assert claim({"code": code, "npw": password, "cpw": password}) == 2
            digest = hashlib.md5(password.encode()).hexdigest()
            assert server.get_json("jo", {"pw": digest})["ipas"] == 0
            assert server.get_json("jo") == {"fwv": version}
            assert server.get_json("sp", {"pw": digest, "npw": marker, "cpw": marker})["result"] == 17
            assert server.get_json("cp", {"pw": digest, "pid": -1, "name": "Recovery fixture",
                                         "v": "[0,127,0,[360,0,0,0],[60,0,0,0,0,0,0,0]]"})["result"] == 1
            # A local recovery command must not race the active service.
            blocked = subprocess.run([str(binary), "-d", server.temp_dir.name, "--reset-password"],
                                     capture_output=True, timeout=5)
            assert blocked.returncode != 0
            shutil.copytree(server.temp_dir.name, seed, dirs_exist_ok=True)
        with DemoServer(binary, port, seed) as server:
            assert server.get_json("jo", {"pw": digest})["ipas"] == 0
            assert server.get_json("jo") == {"fwv": version}
        # Offline recovery keeps other settings and stored programs intact.
        before = (seed / "sopts.dat").read_bytes()[MAX_SOPTS_SIZE:]
        programs = (seed / "prog.dat").read_bytes()
        reset = subprocess.run([str(binary), "-d", str(seed), "--reset-password"],
                               capture_output=True, timeout=5)
        assert reset.returncode == 0, reset.stderr
        assert (seed / "sopts.dat").read_bytes()[MAX_SOPTS_SIZE:] == before
        assert (seed / "prog.dat").read_bytes() == programs
        with DemoServer(binary, port, seed) as server:
            assert server.get_json("jo", {"pw": digest}) == {"fwv": version}
            assert (Path(server.temp_dir.name) / "sopts.dat").stat().st_mode & 0o777 == 0o600
            log = (Path(server.temp_dir.name) / "server.log").read_text()
            assert "OpenSprinkler setup code: " in log and f"OpenSprinkler setup code: {code}" not in log
        print("PASS first-use claim, persistent password and one-way Ignore Password")


def check_unsupported_lock(binary, port):
    if not sys.platform.startswith("linux"):
        return
    import os
    # Simulate a filesystem without advisory locks without needing a mount
    # or changing the real host's filesystem configuration.
    with tempfile.TemporaryDirectory(prefix="opensprinkler-lock-") as directory:
        library = Path(directory) / "no-lock.so"
        subprocess.run(["cc", "-shared", "-fPIC", "-x", "c", "-", "-o", str(library)],
                       input=b"#include <errno.h>\nint flock(int fd, int op) { errno = ENOLCK; return -1; }\n",
                       check=True)
        env = dict(os.environ, LD_PRELOAD=str(library))
        with DemoServer(binary, port, env=env) as server:
            assert server.get_json("jo")["ipas"] == 0
            log = (Path(server.temp_dir.name) / "server.log").read_text()
            assert "continuing without a directory lock" in log
            before = (Path(server.temp_dir.name) / "sopts.dat").read_bytes()
            refused = subprocess.run([str(binary), "-d", server.temp_dir.name, "--reset-password"],
                                     env=env, capture_output=True, timeout=5)
            assert refused.returncode != 0 and b"password recovery refused" in refused.stderr
            assert (Path(server.temp_dir.name) / "sopts.dat").read_bytes() == before
    print("PASS unsupported directory lock permits service, refuses offline recovery")


def check_nested_option_encodings(server):
    original_name = server.get_json("jc")["dname"]
    for hostname in ("os-test", ""):
        result = server.get_json("co", {"hname": hostname, "dname": "must-not-change"})
        assert result == {"result": 48, "item": "hname"}, result
        assert server.get_json("jc")["dname"] == original_name
    assert "hostname" not in server.get_json("db")

    legacy_values = {
        "wto": {"h": 20, "t": 50, "r": 100},
        "otc": {"en": 0, "token": "legacy-token"},
        "mqtt": {"en": 0, "host": "legacy-broker", "port": 1883},
        "email": {"en": 0, "host": "legacy-mail", "port": 465},
    }
    braced_values = {
        "wto": {"h": 30, "t": 60, "r": 90},
        "otc": {"en": 0, "token": "braced-token"},
        "mqtt": {"en": 0, "host": "braced-broker", "extra": {"nested": 1}},
        "email": {"en": 0, "host": "braced-mail", "port": 587},
    }

    for key, value in legacy_values.items():
        encoded = json.dumps(value, separators=(",", ":"))[1:-1]
        result = server.get_json("co", {key: encoded})
        assert result["result"] == 1, (key, result)
        assert server.get_json("jc")[key] == value, key

    for key, value in braced_values.items():
        encoded = json.dumps(value, separators=(",", ":"))
        result = server.get_json("co", {key: encoded})
        assert result["result"] == 1, (key, result)
        assert server.get_json("jc")[key] == value, key

    # Empty complete objects normalize to empty stored fragments and remain
    # objects when emitted by /jc and /ja.
    for key in braced_values:
        result = server.get_json("co", {key: "{}"})
        assert result["result"] == 1, (key, result)
        assert server.get_json("jc")[key] == {}, key
    server.get_json("ja")
    print("PASS nested option object encodings")


def check_control_commands(server):
    result = server.get_json("cm", {"sid": 0, "en": 1, "t": 64800, "qo": 0})
    assert result["result"] == 1, result
    deadline = time.monotonic() + 3
    while True:
        status = server.get_json("jc")
        if status["ps"][0][0] == 99 or time.monotonic() >= deadline:
            break
        time.sleep(0.05)
    assert status["ps"][0][0] == 99, status["ps"][0]
    assert status["nq"] == 1, status["nq"]

    result = server.get_json("cv", {"rsn": 0, "rbt": 0})
    assert result["result"] == 1, result
    status = server.get_json("jc")
    assert status["ps"][0][0] == 99, status["ps"][0]

    result = server.get_json("cm", {"sid": 0, "en": 1, "t": 30})
    assert result["result"] == 0x30, result
    status = server.get_json("jc")
    assert status["ps"][0][0] == 99, status["ps"][0]

    result = server.get_json("cm", {"sid": 0, "en": 0})
    assert result["result"] == 1, result
    deadline = time.monotonic() + 3
    while time.monotonic() < deadline:
        status = server.get_json("jc")
        if status["nq"] == 0 and status["sbits"][0] == 0:
            break
        time.sleep(0.05)
    assert status["nq"] == 0 and status["sbits"][0] == 0, status

    result = server.get_json("cm", {"sid": 0, "en": 0})
    assert result["result"] == 0x11, result

    result = server.get_json("cv", {"rd": -1})
    assert result["result"] == 0x11, result

    # A timed pause must keep the station off through the expiration tick.
    # Previously pause_state remained set for one tick after pause_timer reached
    # zero, allowing the scheduler to pulse the station on before resuming it.
    try:
        result = server.get_json("cv", {"rsn": 1})
        assert result["result"] == 1, result
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline:
            status = server.get_json("jc")
            if status["nq"] == 0:
                break
            time.sleep(0.05)
        assert status["nq"] == 0, status

        result = server.get_json("cm", {"sid": 0, "en": 1, "t": 12, "qo": 2})
        assert result["result"] == 1, result

        deadline = time.monotonic() + 3
        while time.monotonic() < deadline:
            status = server.get_json("jc")
            if status["sbits"][0] & 1:
                break
            time.sleep(0.05)
        assert status["sbits"][0] & 1, status

        result = server.get_json("pq", {"repl": 2})
        assert result["result"] == 1, result

        deadline = time.monotonic() + 3
        while time.monotonic() < deadline:
            status = server.get_json("jc")
            if status["pq"] == 1 and not (status["sbits"][0] & 1):
                break
            time.sleep(0.05)
        assert status["pq"] == 1 and not (status["sbits"][0] & 1), status

        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            status = server.get_json("jc")
            if status["pq"] == 0:
                break
            assert not (status["sbits"][0] & 1), status
            time.sleep(0.05)
        assert status["pq"] == 0, status

        deadline = time.monotonic() + 3
        while time.monotonic() < deadline:
            status = server.get_json("jc")
            if status["sbits"][0] & 1:
                break
            time.sleep(0.05)
        assert status["sbits"][0] & 1, status
    finally:
        server.get_json("cv", {"rsn": 1})
        server.get_json("pq", {"repl": 0})

    program_count = server.get_json("jp")["nprogs"]
    # Extra entries from a previously larger station setup remain compatible.
    result = server.get_json("cr", {"t": "[64800,0,0,0,0,0,0,0,999]", "cnt": 0})
    assert result["result"] == 1, result
    assert server.get_json("jp")["nprogs"] == program_count
    result = server.get_json("cv", {"rsn": 1})
    assert result["result"] == 1, result

    result = server.get_json("cr", {"t": "[60,0"})
    assert result["result"] == 0x12, result
    print("PASS shared control command behavior")


def check_weather_failsafe(server):
    original_options = server.get_json("jo")
    original_weather_url = server.get_json("jc")["wsp"]
    program_id = None

    def reset_queue():
        result = server.get_json("cv", {"rsn": 1})
        assert result["result"] == 1, result
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline:
            status = server.get_json("jc")
            if status["nq"] == 0:
                return
            time.sleep(0.05)
        raise AssertionError(("queue did not reset", status))

    def wait_for_weather(scale, restricted):
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            status = server.get_json("jc")
            options = server.get_json("jo")
            if (status["wterr"] == 0 and status["wtrestr"] == restricted and
                    options["wl"] == scale):
                return
            time.sleep(0.05)
        raise AssertionError(("weather response not applied", status, options))

    def start_guard_station():
        result = server.get_json("cm", {"sid": 7, "en": 1, "t": 120, "qo": 2})
        assert result["result"] == 1, result
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline:
            status = server.get_json("jc")
            if status["ps"][7][0] == 99:
                return
            time.sleep(0.05)
        raise AssertionError(("guard station did not start", status))

    def assert_scaled_runs(expected_duration):
        result = server.get_json(
            "cr", {"t": "[100,0,0,0,0,0,0,0]", "uwt": 1, "qo": 0}
        )
        assert result["result"] == 1, result
        result = server.get_json("mp", {"pid": program_id, "uwt": 1, "qo": 0})
        assert result["result"] == 1, result
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline:
            status = server.get_json("jc")
            if status["ps"][0][0] and status["ps"][1][0]:
                break
            time.sleep(0.05)
        assert status["ps"][0][1] == expected_duration, status["ps"][0]
        assert status["ps"][1][1] == expected_duration, status["ps"][1]

    with WeatherMock() as weather:
        try:
            server.set_string_option(SOPT_WEATHER_URL, weather.url)
            program_id = server.get_json("jp")["nprogs"]
            packed_program = json.dumps(
                [3, 127, 0, [0, 0, 0, 0], [0, 100, 0, 0, 0, 0, 0, 0]],
                separators=(",", ":"),
            )
            result = server.get_json("cp", {
                "pid": -1,
                "v": packed_program,
                "name": "Weather fail-safe test",
            })
            assert result["result"] == 1, result

            # A fresh restricted Zimmerman response with wl=0 would suppress
            # both runs. Keep cleanup deferred while its short test freshness
            # horizon expires; the consumers must then ignore both values.
            weather.set_response(0, 1)
            result = server.get_json("co", {"uwt": 1, "wl": 0})
            assert result["result"] == 1, result
            wait_for_weather(0, 1)
            start_guard_station()
            time.sleep(2.2)
            status = server.get_json("jc")
            assert status["wtrestr"] == 1, status
            assert server.get_json("jo")["wl"] == 0
            assert_scaled_runs(100)

            # Restrictions also expire under Manual, but the locally selected
            # water level remains effective.
            reset_queue()
            weather.set_response(40, 1)
            result = server.get_json("co", {"uwt": 0, "wl": 40})
            assert result["result"] == 1, result
            wait_for_weather(40, 1)
            start_guard_station()
            time.sleep(2.2)
            status = server.get_json("jc")
            assert status["wtrestr"] == 1, status
            assert_scaled_runs(40)
        finally:
            reset_queue()
            if program_id is not None and program_id < server.get_json("jp")["nprogs"]:
                server.get_json("dp", {"pid": program_id})

            # Force a final weather-state reset, restore the original settings,
            # and let the mock satisfy the resulting immediate query before its
            # URL is removed.
            alternate_method = 0 if original_options["uwt"] != 0 else 1
            server.get_json("co", {"uwt": alternate_method})
            weather.set_response(original_options["wl"], 0)
            server.get_json("co", {
                "uwt": original_options["uwt"],
                "wl": original_options["wl"],
            })
            wait_for_weather(original_options["wl"], 0)
            server.set_string_option(SOPT_WEATHER_URL, original_weather_url)

    print("PASS stale weather fail-safe integration")


def check_bundle_commands(server):
    assert server.get_json("cv", {"rsn": 1})["result"] == 1
    deadline = time.monotonic() + 3
    while time.monotonic() < deadline and server.get_json("jc")["nq"]:
        time.sleep(0.05)
    assert server.get_json("jc")["nq"] == 0

    station_data = server.get_json("jn")
    board_count = len(station_data["stn_bnd"])
    assert board_count >= 1

    def membership(*station_ids):
        boards = [0] * board_count
        for sid in station_ids:
            boards[sid // 8] |= 1 << (sid % 8)
        return "".join(f"{value:02X}" for value in boards)

    # The advertised member-type capability and API enforcement must agree.
    # Every setup is asserted independently so an invalid fixture cannot count
    # as a successful member rejection. Demo intentionally exposes no GPIO pin,
    # so type 3 is covered by the native type-mask matrix instead.
    member_type_mask = station_data["bmt"]
    type_payloads = {
        0: "0",
        1: "05331305333C0021",
        2: "C0A80050005000",
        4: "example.com,80,on,off",
        5: "example.com,443,on,off",
        6: "00000000000000000000000000000000X00",
        7: membership(7),
    }
    candidate_sid = 6
    for station_type, payload in type_payloads.items():
        assert server.get_json("cs", {"sid": 0, "st": 0, "sd": "0", "p0": 0})["result"] == 1
        setup = server.get_json("cs", {
            "sid": candidate_sid,
            "st": station_type,
            "sd": payload,
            "p0": 0 if station_type == 0 else 1 << candidate_sid,
        })
        assert setup["result"] == 1, (station_type, setup)
        member_result = server.get_json("cs", {
            "sid": 0, "st": 7, "sd": membership(candidate_sid)
        })["result"]
        advertised = bool(member_type_mask & (1 << station_type))
        assert (member_result == 1) == advertised, (station_type, member_result, member_type_mask)

    assert server.get_json("cs", {"sid": 0, "st": 0, "sd": "0", "p0": 0})["result"] == 1
    assert server.get_json("cs", {"sid": candidate_sid, "st": 0, "sd": "0", "p0": 0})["result"] == 1

    # Bundle 1 claims stations 2 and 3. Its own bit is forbidden.
    result = server.get_json("cs", {"sid": 0, "st": 7, "sd": membership(1, 2)})
    assert result["result"] == 1, result
    assert server.get_json("je")["0"]["st"] == 7
    assert server.get_json("cs", {"sid": 0, "st": 7, "sd": membership(0)})["result"] == 0x11

    # Referenced members cannot become any special-station type, and
    # unsupported special stations cannot be added as bundle members.
    assert server.get_json("cs", {
        "sid": 1, "st": 4, "sd": "example.com,80,on,off"
    })["result"] == 0x30
    assert server.get_json("cs", {
        "sid": 1, "st": 7, "sd": membership(3)
    })["result"] == 0x30
    assert server.get_json("cs", {
        "sid": 3, "st": 4, "sd": "example.com,80,on,off", "p0": 9
    })["result"] == 1
    assert server.get_json("cs", {
        "sid": 0, "st": 7, "sd": membership(1, 3)
    })["result"] == 0x11
    assert server.get_json("cs", {"sid": 3, "st": 0, "sd": "0", "p0": 1})["result"] == 1

    # A bundle member cannot subsequently become a master.
    assert server.get_json("co", {"mas": 2})["result"] == 0x11

    # Five member transitions need 1.25 seconds, plus at least one second of
    # runtime for the final member. Queue timing rounds that up to 3 seconds.
    assert server.get_json("cs", {
        "sid": 0, "st": 7, "sd": membership(1, 2, 3, 4, 5)
    })["result"] == 1
    assert server.get_json("cm", {"sid": 0, "en": 1, "t": 1})["result"] == 1
    deadline = time.monotonic() + 3
    while time.monotonic() < deadline:
        status = server.get_json("jc")
        if status["ps"][0][0] != 0:
            break
        time.sleep(0.05)
    assert status["ps"][0][1] >= 3, status["ps"][0]
    assert server.get_json("cv", {"rsn": 1})["result"] == 1
    deadline = time.monotonic() + 3
    while time.monotonic() < deadline:
        status = server.get_json("jc")
        if status["nq"] == 0 and status["sbits"][0] == 0:
            break
        time.sleep(0.05)
    assert status["nq"] == 0 and status["sbits"][0] == 0
    assert server.get_json("cs", {"sid": 0, "st": 7, "sd": membership(1, 2)})["result"] == 1

    # Disabled members are skipped. Re-enabling one while the leader is active
    # adds its derived claim through the same staggered output path.
    assert server.get_json("cs", {"d0": 4})["result"] == 1
    result = server.get_json("cm", {"sid": 0, "en": 1, "t": 60})
    assert result["result"] == 1, result
    deadline = time.monotonic() + 5
    status = None
    while time.monotonic() < deadline:
        status = server.get_json("jc")
        if status["sbits"][0] & 0x03 == 0x03:
            break
        time.sleep(0.05)
    assert status["sbits"][0] & 0x03 == 0x03, status["sbits"]
    time.sleep(0.5)
    assert server.get_json("jc")["sbits"][0] & 0x04 == 0
    assert server.get_json("cs", {"d0": 0})["result"] == 1
    deadline = time.monotonic() + 3
    while time.monotonic() < deadline:
        status = server.get_json("jc")
        if status["sbits"][0] & 0x07 == 0x07:
            break
        time.sleep(0.05)
    assert status["sbits"][0] & 0x07 == 0x07, status["sbits"]
    assert status["bap"][0] & 0x07 == 0x06, status["bap"]
    assert status["ps"][0][0] != 0, status["ps"][0]

    # Derived-only activity is not an individual /cm run.
    derived_stop = server.get_json("cm", {"sid": 1, "en": 0})
    assert derived_stop["result"] == 0x11, derived_stop
    after_derived_stop = server.get_json("jc")
    assert after_derived_stop["ps"][0][0] != 0, after_derived_stop["ps"][0]

    # Removing an individual claim does not defeat the bundle's OR claim.
    assert server.get_json("cs", {"g1": 255})["result"] == 1
    assert server.get_json("cm", {"sid": 1, "en": 1, "t": 1})["result"] == 1
    deadline = time.monotonic() + 5
    saw_individual_run = False
    while time.monotonic() < deadline:
        status = server.get_json("jc")
        if status["ps"][1][0] != 0:
            saw_individual_run = True
        if saw_individual_run and status["ps"][1][0] == 0:
            break
        time.sleep(0.05)
    assert saw_individual_run and status["ps"][1][0] == 0
    assert status["sbits"][0] & 0x02
    assert status["bap"][0] & 0x02
    assert server.get_json("cs", {"g1": 0})["result"] == 1

    # A member's master binding contributes to the bundle leader's demand window.
    assert server.get_json("cv", {"rsn": 1})["result"] == 1
    deadline = time.monotonic() + 3
    while time.monotonic() < deadline:
        status = server.get_json("jc")
        if status["sbits"][0] & 0x07 == 0:
            break
        time.sleep(0.05)
    assert status["sbits"][0] & 0x07 == 0
    assert server.get_json("cs", {"m0": 2})["result"] == 1
    assert server.get_json("co", {"mas": 8})["result"] == 1
    assert server.get_json("cm", {"sid": 0, "en": 1, "t": 60})["result"] == 1
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        status = server.get_json("jc")
        if status["sbits"][0] & 0x87 == 0x87:
            break
        time.sleep(0.05)
    assert status["sbits"][0] & 0x87 == 0x87, status["sbits"]
    assert server.get_json("cv", {"rsn": 1})["result"] == 1
    deadline = time.monotonic() + 3
    while time.monotonic() < deadline and server.get_json("jc")["nq"]:
        time.sleep(0.05)
    assert server.get_json("co", {"mas": 0})["result"] == 1
    assert server.get_json("cs", {"m0": 0})["result"] == 1

    # Inserting ahead of a nearly-finished bundle forces it to restart its
    # physical member sequence. Its resumed duration and following station
    # must both account for that new startup interval.
    deadline = time.monotonic() + 3
    while time.monotonic() < deadline and server.get_json("jc")["nq"]:
        time.sleep(0.05)
    assert server.get_json("cs", {"sid": 1, "st": 0, "sd": "0"})["result"] == 1
    station_data = server.get_json("jn")
    assert station_data["stn_spe"][0] & 0x02 == 0, station_data["stn_spe"]
    assert server.get_json("cs", {
        "sid": 0, "st": 7, "sd": membership(1, 2, 3, 4, 5)
    })["result"] == 1
    assert server.get_json("cm", {"sid": 0, "en": 1, "t": 1})["result"] == 1
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        status = server.get_json("jc")
        if status["ps"][0][0] != 0 and status["ps"][0][1] <= 2:
            break
        time.sleep(0.05)
    assert status["ps"][0][0] != 0
    assert server.get_json("cm", {"sid": 6, "en": 1, "t": 2})["result"] == 1
    deadline = time.monotonic() + 4
    while time.monotonic() < deadline:
        status = server.get_json("jc")
        if status["ps"][0][1] <= 1:
            break
        time.sleep(0.05)
    assert server.get_json("cm", {"sid": 7, "en": 1, "t": 1, "qo": 1})["result"] == 1
    deadline = time.monotonic() + 4
    while time.monotonic() < deadline:
        status = server.get_json("jc")
        if status["ps"][0][0] != 0 and status["ps"][0][1] >= 3 and status["ps"][6][2]:
            break
        time.sleep(0.05)
    assert status["ps"][0][1] >= 3, status["ps"][0]
    assert status["ps"][6][2] >= status["ps"][0][2] + 3, (status["ps"][0], status["ps"][6])
    assert server.get_json("cv", {"rsn": 1})["result"] == 1
    print("PASS bundle station behavior")


def check_sprinkler_logs(server):
    assert isinstance(server.get_json("jl", {"hist": 1}), list)
    status, headers, body = server.get_response(
        "jl", {"hist": "all", "fmt": "binary", "page": 1, "count": 2500}
    )
    assert status == 200
    assert headers.get_content_type() == "application/octet-stream"
    assert headers["X-OS-Page-Done"] == "1"
    scanned = int(headers["X-OS-Scanned-Slots"])
    assert 0 <= scanned <= 2500
    assert headers["X-OS-Record-Size"] == "16"
    assert len(headers["X-OS-Next-Cursor"]) == 12
    assert len(body) % 16 == 0 and len(body) // 16 <= scanned
    assert server.get_json("jl", {"hist": 1, "fmt": "binary"})["result"] == 0x12

    day = 10
    log_dir = Path(server.temp_dir.name) / "logs"
    log_dir.mkdir(exist_ok=True)
    (log_dir / f"{day}.txt").write_text(
        "[3,2,90,864100]\n[0,\"wl\",100,864200]\n", encoding="ascii"
    )
    window = {"start": day * 86400, "end": (day + 1) * 86400 - 1}
    # Legacy daily files remain on Linux, but /jl is ring-only in 2.2.1(6).
    assert server.get_json("jl", window) == []
    assert server.get_json("jl", {**window, "type": "wl"}) == []

    binary_params = {**window, "fmt": "binary", "page": 1, "count": 1}
    _, first_headers, first_body = server.get_response("jl", binary_params)
    assert first_headers["X-OS-Page-Done"] == "1"
    assert first_headers["X-OS-Scanned-Slots"] == "0"
    assert first_body == b""
    assert server.get_json("jl", {
        **binary_params, "cursor": "0000000000000000000000000000"
    })["result"] == 0x12

    assert server.get_json("dl", {"day": day})["result"] == 1
    assert server.get_json("jl", window) == []
    assert server.get_json("dl", {"before": 1})["result"] == 1
    print("PASS sprinkler log API")


def check_debug(value):
    require_keys("db", value, ["sprlog_fail", "sprlog_mismatch"])
    require_keys("db", value, ["uptime_s", "loop_max_ms", "peak_ms"])
    require_keys("peak_ms", value["peak_ms"], ["network", "mqtt", "watering", "sync", "weather", "notify"])
    assert all(isinstance(ms, int) and ms >= 0 for ms in value["peak_ms"].values())
    assert value["sprlog_fail"] == 0
    assert value["sprlog_mismatch"] == 0


def check_scoped_file_reads(server):
    assert server.get_json("co", {"ext": 8})["result"] == 1
    policy_path = Path(server.temp_dir.name) / "stnx.dat"
    assert not policy_path.exists()
    assert server.get_json("jn")["cs"] == [[0, 0, 0]] * 72
    assert not policy_path.exists(), "reading missing policies must not create the file"

    names = [f"Zone-{sid:02d}-" + "x" * 24 for sid in range(72)]
    policies = [[sid % 2, (sid + 1) * 60, 120] for sid in range(72)]
    for sid, (enabled, cycle, soak) in enumerate(policies):
        assert server.get_json("cs", {
            f"s{sid}": names[sid], "sid": sid, "cse": enabled,
            "csc": cycle, "css": soak,
        })["result"] == 1
    for endpoint in ("jn", "ja"):
        data = server.get_json(endpoint)
        stations = data if endpoint == "jn" else data["stations"]
        assert stations["snames"] == names
        assert stations["cs"] == policies

    names[71] = "Updated last zone"
    policies[71] = [1, 120, 180]
    assert server.get_json("cs", {
        "s71": names[71], "sid": 71, "cse": 1, "csc": 120, "css": 180,
    })["result"] == 1
    assert server.get_json("jn")["snames"] == names
    assert server.get_json("jn")["cs"] == policies
    for name in ("First device name", "Updated device name"):
        assert server.get_json("co", {"dname": name})["result"] == 1
        assert server.get_json("jc")["dname"] == name
        assert server.get_json("ja")["settings"]["dname"] == name

    original = policy_path.read_bytes()
    policy_path.write_bytes(b"BAD!" + original[4:])
    assert server.get_json("jn")["cs"] == [[0, 0, 0]] * 72
    policy_path.write_bytes(original)
    assert server.get_json("jn")["cs"] == policies
    policy_path.unlink()
    assert server.get_json("jn")["cs"] == [[0, 0, 0]] * 72
    assert not policy_path.exists()
    print("PASS scoped file reads, 72-zone responses and request-to-request freshness")


def check_cycle_runtime(server):
    path = Path(server.temp_dir.name) / "stnx.dat"
    assert server.get_json("cs", {"sid": 0, "cse": 1, "csc": 60, "css": 60})["result"] == 1
    stations = server.get_json("jn")
    assert stations["csver"] == 1 and stations["qmax"] == 255
    assert stations["cs"][0] == [1, 60, 60]
    original = path.read_bytes()
    for bad in ("", "60junk", "-1", "59", "14401"):
        assert server.get_json("cs", {"sid": 0, "csc": bad})["result"] == 0x11
        assert path.read_bytes() == original

    def wait_status(predicate):
        deadline = time.monotonic() + 4
        while time.monotonic() < deadline:
            value = server.get_json("jc")
            if predicate(value):
                return value
            time.sleep(0.05)
        raise AssertionError(value)

    def stop():
        assert server.get_json("cv", {"rsn": 1})["result"] == 1
        wait_status(lambda value: value["nq"] == 0)

    try:
        # Run Once consumes the policy. 121 seconds splits into 41+40+40.
        assert server.get_json("cr", {"t": "[121,0,0,0,0,0,0,0]"})["result"] == 1
        value = wait_status(lambda value: value["ps"][0][0] != 0)
        assert 38 <= value["ps"][0][1] <= 41, value
        assert value["cs"][0][0] == 0 and value["cs"][0][3] >= 118, value
        assert server.get_json("cs", {"sid": 0, "csc": 120})["result"] == 1
        assert server.get_json("jc")["cs"][0][4] <= 41  # live chain keeps its snapshot
        stop()
        assert server.get_json("cs", {"sid": 0, "csc": 60})["result"] == 1

        # Direct manual control remains a bypass unless explicitly opted in.
        assert server.get_json("cm", {"sid": 0, "en": 1, "t": 121})["result"] == 1
        value = wait_status(lambda value: value["ps"][0][0] != 0)
        assert value["ps"][0][1] > 100, value
        stop()
        assert server.get_json("cm", {"sid": 0, "en": 1, "t": 121, "cs": 1})["result"] == 1
        value = wait_status(lambda value: value["ps"][0][0] != 0)
        assert 38 <= value["ps"][0][1] <= 41, value
        stop()
        assert server.get_json("cm", {"sid": 0, "en": 1, "t": 121, "cs": 2})["result"] == 0x11

        # RE bypasses even the explicit flag. No change to stored policy.
        assert server.get_json("cv", {"re": 1})["result"] == 1
        assert server.get_json("cm", {"sid": 0, "en": 1, "t": 121, "cs": 1})["result"] == 1
        value = wait_status(lambda value: value["ps"][0][0] != 0)
        assert value["ps"][0][1] > 100, value
        stop()
        assert path.read_bytes() == original
        assert server.get_json("cv", {"re": 0})["result"] == 1

        # Replacement stops a bypass run but must retain its station-wide soak.
        assert server.get_json("cm", {"sid": 0, "en": 1, "t": 121})["result"] == 1
        wait_status(lambda value: value["sbits"][0] & 1)
        assert server.get_json("cr", {"t": "[121,0,0,0,0,0,0,0]", "qo": 2})["result"] == 1
        value = server.get_json("jc")
        assert value["nq"] == 1 and not value["sbits"][0] & 1, value
        assert value["cs"][0][6] >= value["devt"] + 58, value

        # This disposable DEMO exercises the clock-reset path without setting the host clock.
        assert server.get_json("co", {"ntp": 0, "ttt": value["devt"]})["result"] == 1
        assert server.get_json("jc")["nq"] == 0
        assert server.get_json("cr", {"t": "[121,0,0,0,0,0,0,0]"})["result"] == 1
        value = wait_status(lambda value: value["sbits"][0] & 1)
        assert value["cs"][0][2] == 1, value
        stop()

        # A malformed file stays untouched and falls back to ordinary watering.
        path.write_bytes(b"bad file")
        assert server.get_json("cm", {"sid": 0, "en": 1, "t": 121, "cs": 1})["result"] == 1
        value = wait_status(lambda value: value["ps"][0][0] != 0)
        assert value["ps"][0][1] > 100, value
        assert path.read_bytes() == b"bad file"
        assert value["cserr"] == 1, value
        stop()
        assert server.get_json("cs", {"csreset": 1})["result"] == 1
        assert server.get_json("jn")["cs"][0] == [0, 0, 0]
        assert server.get_json("jc")["cserr"] == 0
    finally:
        server.get_json("cv", {"rsn": 1, "re": 0})
        path.unlink(missing_ok=True)
    print("PASS cycle/soak runtime admission integration")


def check_clock_gate(server):
    def wait_output(mask):
        deadline = time.monotonic() + 4
        while time.monotonic() < deadline:
            status = server.get_json("jc")
            if status["sbits"][0] == mask and status["nq"] == int(bool(mask)):
                return status
            time.sleep(0.05)
        raise AssertionError((mask, status["ps"], status["sbits"]))

    # Same local minute on either side of the UTC cutoff. Test Demo only:
    # /co changes a process-local offset, never the computer clock.
    cutoff = 1767225600
    program = [65, 127, 0, [0, -1, -1, -1], [30] + [0] * 7]
    assert server.get_json("cp", {"pid": -1, "v": json.dumps(program, separators=(",", ":")),
                                  "name": "Midnight"})["result"] == 1
    assert server.get_json("co", {"ntp": 0, "tz": 52, "ttt": cutoff - 3600 + 5})["result"] == 1
    time.sleep(1.2)
    status = server.get_json("jc")
    assert status["clock_valid"] == 0 and status["nq"] == 0, status["ps"]
    assert status["devt"] // 60 == cutoff // 60
    for command, params in [("cm", {"sid": 1, "en": 1, "t": 15}),
                            ("cr", {"t": "[0,15,0,0,0,0,0,0]"})]:
        assert server.get_json(command, params)["result"] == 1
        assert wait_output(2)["clock_valid"] == 0
        assert server.get_json("cv", {"rsn": 1})["result"] == 1
        wait_output(0)
    assert server.get_json("co", {"tz": 48, "ttt": cutoff + 25})["result"] == 1
    status = wait_output(1)
    assert status["clock_valid"] == 1 and status["ps"][0][0] == 1, status["ps"]
    print("PASS invalid UTC blocks scheduling but allows manual and Run-Once commands")


def check_disabled_programs(server):
    # Jump the controller clock, not the host clock. Stay away from the
    # minute boundary while installing two adjacent single-run programs.
    while server.get_json("jc")["devt"] % 60 >= 55:
        time.sleep(0.2)
    tz = server.get_json("jo")["tz"]
    now = server.get_json("jc")["devt"]
    assert server.get_json("cv", {"en": 0})["result"] == 1
    for offset, enabled in [(1, False), (2, True)]:
        day, seconds = divmod(now + offset * 900, 86400)
        for i in range(2):
            packed = json.dumps([81, day >> 8, day & 255, [seconds // 60, -1, -1, -1],
                                 [15 if j == i else 0 for j in range(8)]], separators=(",", ":"))
            assert server.get_json("cp", {"pid": -1, "v": packed, "name": f"Once {i}"})["result"] == 1
        if enabled:
            assert server.get_json("cv", {"en": 1})["result"] == 1
        assert server.get_json("co", {"tz": tz + offset})["result"] == 1
        deadline = time.monotonic() + 3
        while server.get_json("jp")["nprogs"] and time.monotonic() < deadline:
            time.sleep(0.05)
        log = Path(server.log_file.name).read_text()
        assert log.count("test: program notification") == (2 if enabled else 0), log[-500:]
        assert server.get_json("jp")["nprogs"] == 0
        if not enabled:
            assert not any(server.get_json("js")["sn"])
    print("PASS disabled schedules, adjacent single-run expiry and re-enable")


def check_program_daterange_defaults(server):
    # /cp reuses one program buffer; a request without from/to must get the
    # default date range, not the previous request's dates.
    packed = json.dumps([0, 127, 0, [0, 0, 0, 0], [60, 0, 0, 0, 0, 0, 0, 0]], separators=(",", ":"))
    first = server.get_json("jp")["nprogs"]
    try:
        assert server.get_json("cp", {"pid": -1, "v": packed, "name": "Range default"})["result"] == 1
        assert server.get_json("cp", {"pid": -1, "v": packed, "name": "Range set",
                                      "from": 2 * 32 + 5, "to": 11 * 32 + 20})["result"] == 1
        assert server.get_json("cp", {"pid": -1, "v": packed, "name": "Range after"})["result"] == 1
        assert server.get_json("cp", {"pid": first + 1, "v": packed, "name": "Range set",
                                      "from": 3 * 32 + 1, "to": 4 * 32 + 1})["result"] == 1
        assert server.get_json("cp", {"pid": first, "v": packed, "name": "Range modified"})["result"] == 1
        programs = server.get_json("jp")["pd"]
        default_range = programs[first][6][1:]
        assert programs[first + 1][6][1:] == [3 * 32 + 1, 4 * 32 + 1], programs[first + 1]
        assert programs[first + 2][6][1:] == default_range, programs[first + 2]
        assert programs[first][6][1:] == default_range, programs[first]
        assert default_range != [3 * 32 + 1, 4 * 32 + 1], default_range
    finally:
        while server.get_json("jp")["nprogs"] > first:
            server.get_json("dp", {"pid": first})
    print("PASS /cp date range defaults")


def check_atomic_admission(server):
    # Long durations keep this independent of wall-clock progress while filling
    # the production Linux queue to its 255-slot boundary.
    program_id = server.get_json("jp")["nprogs"]
    packed = json.dumps([1, 127, 0, [0, 0, 0, 0], [1200, 1200, 0, 0, 0, 0, 0, 0]], separators=(",", ":"))
    assert server.get_json("cp", {"pid": -1, "v": packed, "name": "Atomic admission"})["result"] == 1
    try:
        for sid in range(8):
            assert server.get_json("cs", {"sid": sid, "cse": 1, "csc": 1200, "css": 60})["result"] == 1
        for _ in range(31):
            assert server.get_json("cr", {"t": "[1200,1200,1200,1200,1200,1200,1200,1200]", "qo": 0})["result"] == 1
        assert server.get_json("cr", {"t": "[1200,1200,1200,1200,1200,1200,0,0]", "qo": 0})["result"] == 1
        deadline = time.monotonic() + 3
        before = server.get_json("jc")
        while before["ps"][0][0] == 0 and time.monotonic() < deadline:
            time.sleep(0.05)
            before = server.get_json("jc")
        assert before["ps"][0][0] != 0, before
        assert before["nq"] == 254, before
        starts = [station[2] for station in before["ps"]]
        programs_before = server.get_json("jp")
        # Neither insertion nor the repeat-save side effect can precede admission.
        assert server.get_json("cr", {
            "t": "[1200,1200,0,0,0,0,0,0]", "qo": 1, "cnt": 2, "int": 10
        })["result"] == 0x30
        result = server.get_json("mp", {"pid": program_id, "qo": 1})
        assert result["result"] == 0x30, (result, server.get_json("jp"), server.get_json("jc"))
        after = server.get_json("jc")
        assert after["nq"] == 254 and after["qrej"] == before["qrej"] + 2, after
        assert [station[2] for station in after["ps"]] == starts
        assert server.get_json("jp") == programs_before
        assert server.get_json("cr", {"t": "[1200,0,0,0,0,0,0,0]", "qo": 0})["result"] == 1
        assert server.get_json("jc")["nq"] == 255
        assert len(server.get_json("jc")["cs"]) == 255
        assert server.get_json("cr", {"t": "[1200,0,0,0,0,0,0,0]", "qo": 0})["result"] == 0x30
        # Empty or malformed replacements do not discard accepted work.
        assert server.get_json("cr", {"t": "[0,0,0,0,0,0,0,0]", "qo": 2})["result"] == 0x10
        assert server.get_json("cr", {"t": "[oops]", "qo": 2})["result"] != 1
        assert server.get_json("jc")["nq"] == 255
        assert server.get_json("mp", {"pid": program_id, "qo": 2})["result"] == 1
        assert server.get_json("jc")["nq"] == 2
        # A successful repeated Run Once both persists its repeat and replaces the queue.
        assert server.get_json("cr", {
            "t": "[1200,0,0,0,0,0,0,0]", "cnt": 2, "int": 10, "qo": 2
        })["result"] == 1
        assert server.get_json("jc")["nq"] == 1
        assert server.get_json("jp")["nprogs"] == programs_before["nprogs"] + 1
    finally:
        server.get_json("cv", {"rsn": 1})
        server.get_json("dp", {"pid": -1})
        server.get_json("cs", {"csreset": 1})
    print("PASS atomic program/Run Once admission at queue capacity")


def check_remote_extension_policy(server):
    options = server.get_json("jo")
    program_id = server.get_json("jp")["nprogs"]
    target = (server.get_json("jc")["devt"] // 60 + 1) * 60
    packed = json.dumps([3, 127, 0, [target // 60 % 1440, 0, 0, 0],
                         [120, 0, 0, 0, 0, 0, 0, 0]], separators=(",", ":"))
    assert server.get_json("cp", {"pid": -1, "v": packed, "name": "RE policy"})["result"] == 1
    def wait_status(predicate, timeout=4):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            status = server.get_json("jc")
            if predicate(status):
                return status
            time.sleep(0.1)
        raise AssertionError(status)

    try:
        assert server.get_json("cm", {"sid": 0, "en": 1, "t": 120})["result"] == 1
        assert server.get_json("pq", {"repl": 120})["result"] == 1
        assert server.get_json("cv", {"re": 1})["result"] == 1
        status = server.get_json("jc")
        assert status["nq"] == 0 and status["pq"] == 0 and not any(status["sbits"]), status
        # Crossing an automatic start minute in RE must not enqueue the program.
        assert server.get_json("co", {"uwt": 0, "wl": 25})["result"] == 1
        # DEMO uses the host clock; wait for the real minute boundary.
        wait_status(lambda value: value["devt"] >= target + 1, timeout=65)
        assert server.get_json("jc")["nq"] == 0
        assert server.get_json("mp", {"pid": program_id, "uwt": 1, "usa": 1})["result"] == 1
        status = wait_status(lambda value: value["ps"][0][0] != 0)
        assert status["ps"][0][1] >= 118, status
        assert server.get_json("cr", {"t": "[120,0,0,0,0,0,0,0]", "uwt": 1})["result"] == 1
        status = wait_status(lambda value: value["ps"][0][0] != 0)
        assert status["ps"][0][1] >= 118, status
        before = server.get_json("jp")["nprogs"]
        assert server.get_json("cr", {"t": "[120]", "cnt": 2, "int": 10})["result"] == 48
        assert server.get_json("jp")["nprogs"] == before
        assert server.get_json("jc")["nq"] == 1  # rejection does not replace live work
    finally:
        server.get_json("dp", {"pid": program_id})
        server.get_json("cv", {"rsn": 1, "re": 0})
        server.get_json("co", {key: options[key] for key in ("uwt", "wl")})
    print("PASS passive Remote Extension policy")


def check_analog_port_contract(server):
    before = server.get_json("jo")
    # Unsupported Analog mode must fail before changing another option.
    result = server.get_json("co", {"sn1t": 4, "wl": 77})
    assert result["result"] == 0x30 and result["item"] == "sn1t"
    assert server.get_json("jo")["wl"] == before["wl"]
    assert server.get_json("jo")["sn1t"] == before["sn1t"]
    assert server.get_json("co", {"sn1t": before["sn1t"]})["result"] == 1
    assert server.get_json("csn", {"sid": -1, "type": 5, "input": 0})["result"] == 0x30
    assert server.get_json("csn", {"sid": -1, "type": 5, "input": 4})["result"] == 17
    assert server.get_json("csn", {"sid": -1, "type": 4, "input": 3})["result"] == 17
    # A disabled onboard digital definition is still a stored reference.
    assert server.get_json("csn", {"sid": -1, "type": 4, "input": 0, "flag": 0})["result"] == 1
    assert server.get_json("co", {"sn1t": before["sn1t"]})["result"] == 1
    assert server.get_json("dsn", {"sid": -1})["result"] == 1
    print("PASS onboard analog capability and transactional mode validation")


def run_contract(server):
    checks = [
        ("jo", check_options),
        ("jc", check_controller),
        ("jn", check_stations),
        ("jp", check_programs),
        ("jsn", check_sensors),
        ("jsd", check_sensor_definitions),
        ("jpa", check_program_adjustments),
        ("ja", check_combined),
        ("db", check_debug),
    ]
    for endpoint, check in checks:
        check(server.get_json(endpoint))
        print(f"PASS /{endpoint}")
    check_control_commands(server)
    check_weather_failsafe(server)
    check_bundle_commands(server)
    check_sprinkler_logs(server)
    check_nested_option_encodings(server)
    check_analog_port_contract(server)
    check_remote_extension_policy(server)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", default="./OpenSprinkler")
    parser.add_argument("--port", type=int, default=18080)
    parser.add_argument("--check-auth", action="store_true", help="Require OS_TEST_AUTH Demo build")
    args = parser.parse_args()

    binary = Path(args.binary).resolve()
    if not binary.is_file():
        parser.error(f"firmware binary not found: {binary}")

    with DemoServer(binary, args.port) as server:
        run_contract(server)
    with DemoServer(binary, args.port) as server:
        check_request_bodies(server)
    if args.check_auth:
        with DemoServer(binary, args.port) as server:
            check_password_discovery(server)
        check_ownership(binary, args.port)
        check_unsupported_lock(binary, args.port)
    with DemoServer(binary, args.port) as server:
        check_scoped_file_reads(server)
    with DemoServer(binary, args.port) as server:
        check_cycle_runtime(server)
    with DemoServer(binary, args.port) as server:
        check_atomic_admission(server)
    with DemoServer(binary, args.port) as server:
        check_program_daterange_defaults(server)
    with DemoServer(binary, args.port) as server:
        check_disabled_programs(server)
    with DemoServer(binary, args.port) as server:
        check_clock_gate(server)


if __name__ == "__main__":
    main()
