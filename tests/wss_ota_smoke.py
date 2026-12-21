"""Bench-only v4 WSS OTA preflight. No image is uploaded or installed."""
import argparse
import getpass
import hashlib
import json
import time
import urllib.error
import urllib.parse
import urllib.request


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host", help="Isolated v4 bench controller's LAN address")
    parser.add_argument("--port", type=int, default=80)
    args = parser.parse_args()
    password = hashlib.md5(getpass.getpass("Controller password: ").encode()).hexdigest()
    query = urllib.parse.urlencode({"pw": password})
    base = f"http://{args.host}:{args.port}"
    updater = f"http://{args.host}:8080"
    http = urllib.request.build_opener(urllib.request.ProxyHandler({}))

    def request(url, data=None):
        req = urllib.request.Request(url, data=data, headers={"Content-Type": "application/json"})
        try:
            with http.open(req, timeout=5) as response:
                return response.status, json.load(response)
        except urllib.error.HTTPError as response:
            return response.code, None

    def debug():
        return request(base + "/db")[1]

    def controller():
        return request(base + "/jc?" + query)[1]

    initial = debug()
    assert not initial["wss_setup"]["ota_hold"], "Existing OTA hold"
    status = controller()
    assert status["otcwss"] == 1, "Effective WSS must be enabled"
    assert not any(status["sbits"]) and status["otcs"] == 3

    status, _ = request(updater + "/update/prepare?pw=wrong", b"{}")
    assert status == 401
    assert not debug()["wss_setup"]["ota_hold"] and controller()["otcs"] == 3
    print("PASS authentication failure leaves WSS online")

    # Missing release ID and signature: exercises pre-body authorization
    # and the hold, but cannot prepare a release or open a flash writer.
    status, result = request(updater + "/update/prepare?" + query, b"{}")
    assert status == 200 and result["result"] != 1
    assert debug()["wss_setup"]["ota_hold"] and controller()["otcs"] != 3
    print("PASS authorized preflight pauses WSS without opening a flash writer")

    deadline = time.monotonic() + 45
    while time.monotonic() < deadline:
        current = debug()
        assert current["uptime_s"] >= initial["uptime_s"]
        if not current["wss_setup"]["ota_hold"] and controller()["otcs"] == 3:
            assert controller()["otcwss"] == 1, "Recovered using a different transport"
            print("PASS WSS reconnects after the OTA hold expires")
            return
        time.sleep(0.5)
    raise AssertionError("WSS did not recover within 45 seconds")


if __name__ == "__main__":
    main()
