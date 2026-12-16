"""Loopback Demo regression for encrypted SMTP and queued single-run names.

After make test-api, run with no arguments for implicit TLS via Demo or
--starttls for a direct check of the same SMTP object on an ephemeral port.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
from email import policy
from email.parser import BytesParser
import json
from pathlib import Path
import socket
import ssl
import subprocess
import tempfile
import time

from api_contract import DemoServer


def receive(listener, context, starttls):
    conn, _ = listener.accept()
    with conn:
        conn.settimeout(6)
        if starttls:
            conn.sendall(b"220 localhost\r\n")
            with conn.makefile("rb") as plain:
                assert plain.readline().startswith(b"EHLO ")
                conn.sendall(b"250-localhost\r\n250 STARTTLS\r\n")
                assert plain.readline() == b"STARTTLS\r\n", "expected STARTTLS before AUTH"
                conn.sendall(b"220 Ready\r\n")
        with context.wrap_socket(conn, server_side=True) as tls, tls.makefile("rb") as stream:
            if not starttls:
                tls.sendall(b"220 localhost\r\n")
            for command, reply in [(b"EHLO ", b"250 AUTH PLAIN"), (b"AUTH PLAIN ", b"235 OK"),
                                   (b"MAIL FROM:", b"250 OK"), (b"RCPT TO:", b"250 OK"),
                                   (b"DATA", b"354 Continue")]:
                assert stream.readline().startswith(command), command
                tls.sendall(reply + b"\r\n")
            lines = []
            for line in stream:
                if line == b".\r\n":
                    break
                lines.append(line)
            else:
                raise AssertionError("truncated message")
            tls.sendall(b"250 OK\r\n")
            assert stream.readline() == b"QUIT\r\n"
            tls.sendall(b"221 Bye\r\n")
            return BytesParser(policy=policy.default).parsebytes(b"".join(lines)).get_body().get_content()


def exercise(server, listener, context, starttls):
    config = {"en": 1, "host": "127.0.0.1", "port": listener.getsockname()[1],
              "user": "test@example.invalid", "recipient": "unused@example.invalid", "pass": "demo"}
    assert server.get_json("co", {"ife": 1, "ife2": 0, "email": json.dumps(config)[1:-1]})["result"] == 1
    while server.get_json("jc")["devt"] % 60 >= 55:
        time.sleep(0.2)
    day, seconds = divmod(server.get_json("jc")["devt"] + 900, 86400)
    names = ["First expired", "Second expired"]
    for i, name in enumerate(names):
        program = [81, day >> 8, day & 255, [seconds // 60, -1, -1, -1],
                   [15 if j == i else 0 for j in range(8)]]
        packed = json.dumps(program, separators=(",", ":"))
        assert server.get_json("cp", {"pid": -1, "v": packed, "name": name})["result"] == 1
    with ThreadPoolExecutor(max_workers=1) as worker:
        messages = [worker.submit(receive, listener, context, starttls) for _ in names]
        assert server.get_json("co", {"tz": server.get_json("jo")["tz"] + 1})["result"] == 1
        for name, message in zip(names, messages):
            body = message.result()
            assert "automatically scheduled " + name in body, body
        assert server.get_json("jp")["nprogs"] == 0
    print("PASS", "STARTTLS" if starttls else "implicit TLS", "and both expired program names")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--starttls", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as temp, socket.socket() as listener:
        cert, key = Path(temp) / "cert.pem", Path(temp) / "key.pem"
        subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
                        "-subj", "/CN=localhost", "-keyout", key, "-out", cert, "-days", "1"],
                       check=True, stderr=subprocess.PIPE)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(cert, key)
        listener.bind(("127.0.0.1", 0))
        listener.listen()
        listener.settimeout(6)
        if args.starttls:
            client = Path(temp) / "smtp_client"
            subprocess.run(["cc", "-DSMTP_OPENSSL", "-I.", "tests/smtp_starttls.c", "services/smtp.o",
                            "-lssl", "-lcrypto", "-o", client], check=True)
            with subprocess.Popen([client, str(listener.getsockname()[1])]) as process:
                assert "test message" in receive(listener, context, True)
                assert process.wait(timeout=5) == 0
            print("PASS STARTTLS before AUTH and encrypted delivery")
        else:
            with DemoServer(Path("./OpenSprinkler").resolve(), 18080) as demo:
                exercise(demo, listener, context, False)
