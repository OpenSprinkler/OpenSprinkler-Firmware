#!/usr/bin/env python3
"""Loopback certificate matrix and DEMO timing; never contacts the real cloud.

Requires Python cryptography (test-only) and an opt-in DEMO binary.
"""
import argparse
import base64
import datetime as dt
import hashlib
import ipaddress
import json
import os
from pathlib import Path
import shutil
import socket
import ssl
import struct
import subprocess
import tempfile
import threading
import time

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import rsa
from cryptography.x509.oid import NameOID
from api_contract import DemoServer, PASSWORD_HASH

ROOT = Path(__file__).resolve().parents[1]
NOW = dt.datetime.now(dt.timezone.utc)


def certificate(directory, name, dns, ips=(), issuer=None, start=-1, end=30):
    key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    subject = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, name)])
    issuer_cert, issuer_key = issuer if issuer else (None, key)
    builder = (x509.CertificateBuilder().subject_name(subject)
               .issuer_name(issuer_cert.subject if issuer_cert else subject)
               .public_key(key.public_key()).serial_number(x509.random_serial_number())
               .not_valid_before(NOW + dt.timedelta(days=start))
               .not_valid_after(NOW + dt.timedelta(days=end))
               .add_extension(x509.BasicConstraints(ca=issuer is None, path_length=None), critical=True))
    if issuer:
        builder = builder.add_extension(x509.SubjectAlternativeName(
            [x509.DNSName(d) for d in dns] + [x509.IPAddress(ipaddress.ip_address(i)) for i in ips]), critical=False)
    cert = builder.sign(issuer_key, hashes.SHA256())
    (directory / (name+'.pem')).write_bytes(cert.public_bytes(serialization.Encoding.PEM))
    (directory / (name+'.key')).write_bytes(key.private_bytes(serialization.Encoding.PEM,
        serialization.PrivateFormat.TraditionalOpenSSL, serialization.NoEncryption()))
    return cert, key


def frame(data, opcode=1, fin=True):
    first = opcode | (0x80 if fin else 0)
    if len(data) < 126:
        return bytes([first, len(data)]) + data
    return bytes([first, 126]) + struct.pack('!H', len(data)) + data


def exact(conn, n):
    data = b''
    while len(data) < n:
        chunk = conn.recv(n-len(data))
        if not chunk:
            raise EOFError()
        data += chunk
    return data


def read_frame(conn):
    a, b = exact(conn, 2)
    n = b & 127
    if n == 126:
        n = struct.unpack('!H', exact(conn, 2))[0]
    elif n == 127:
        n = struct.unpack('!Q', exact(conn, 8))[0]
    key = exact(conn, 4) if b & 128 else b''
    data = exact(conn, n)
    if key:
        data = bytes(c ^ key[i % 4] for i, c in enumerate(data))
    return a & 15, bool(a & 128), data


class Server:
    def __init__(self, directory, certificate_name, mode='success', port=0):
        self.context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        self.context.load_cert_chain(directory/(certificate_name+'.pem'), directory/(certificate_name+'.key'))
        self.names, self.requests, self.responses, self.errors = [], [], [], []
        self.context.set_servername_callback(lambda _s, name, _c: self.names.append(name))
        self.mode = mode
        self.stop = threading.Event()
        self.accepted = threading.Event()
        self.listener = socket.socket()
        self.listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.listener.bind(('127.0.0.1', port))
        self.port = self.listener.getsockname()[1]
        self.listener.listen()
        self.listener.settimeout(.1)
        self.thread = threading.Thread(target=self.run, daemon=True)
        self.thread.start()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.stop.set()
        self.thread.join(3)
        self.listener.close()

    def run(self):
        while not self.stop.is_set():
            try:
                raw, _ = self.listener.accept()
            except socket.timeout:
                continue
            except OSError:
                return
            self.accepted.set()
            try:
                with raw:
                    raw.settimeout(7)
                    if self.mode == 'silent_tls':
                        self.stop.wait(7)
                        continue
                    if self.mode == 'plain_silent_upgrade':
                        header = b''
                        while b'\r\n\r\n' not in header:
                            header += exact(raw, 1)
                        self.requests.append(header)
                        self.stop.wait(12)
                        continue
                    with self.context.wrap_socket(raw, server_side=True) as conn:
                        header = b''
                        while b'\r\n\r\n' not in header:
                            header += exact(conn, 1)
                        self.requests.append(header)
                        if self.mode == 'silent_upgrade':
                            self.stop.wait(7)
                            continue
                        key = next(line.split(b':', 1)[1].strip() for line in header.split(b'\r\n')
                                   if line.lower().startswith(b'sec-websocket-key:'))
                        accept = base64.b64encode(hashlib.sha1(key+b'258EAFA5-E914-47DA-95CA-C5AB0DC85B11').digest())
                        upgrade = (b'HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n'
                                   b'Sec-WebSocket-Accept: '+accept+b'\r\n\r\n')
                        if self.mode == 'trickle_upgrade':
                            for byte in upgrade:
                                conn.sendall(bytes([byte]))
                                if self.stop.wait(.1):
                                    break
                            continue
                        if self.mode == 'demo':
                            data = f'FWD: 0001\r\nGET /jc?pw={PASSWORD_HASH} HTTP/1.1\r\n\r\n'.encode()
                            conn.sendall(upgrade+frame(data))
                            response = b''
                            while not self.stop.is_set():
                                opcode, fin, data = read_frame(conn)
                                if opcode == 8:
                                    break
                                if opcode == 9:
                                    conn.sendall(frame(data, 10))
                                    continue
                                if opcode in (0, 1):
                                    response += data
                                    if fin:
                                        self.responses.append(response)
                                        response = b''
                        else:
                            conn.sendall(upgrade+frame(b'first')+frame(b'second'))
                            self.stop.wait(.2)
            except (OSError, EOFError, ssl.SSLError):
                # Invalid certificates and deliberate interruption close the socket.
                pass
            except Exception as e:
                self.errors.append(repr(e))


def environment(ca):
    return dict(os.environ, SSL_CERT_FILE=str(ca), SSL_CERT_DIR=str(ca.parent/'empty'))


def matrix(directory, client):
    env = environment(directory/'ca.pem')
    tests = [('valid', 'localhost', True, 'success'), ('valid', '127.0.0.1', True, 'success'),
             ('wrong', 'localhost', False, 'success'), ('dns_only', '127.0.0.1', False, 'success'),
             ('expired', 'localhost', False, 'success'), ('future', 'localhost', False, 'success'),
             ('untrusted', 'localhost', False, 'success'), ('valid', 'localhost', False, 'silent_tls'),
             ('valid', 'localhost', False, 'silent_upgrade'), ('valid', 'localhost', False, 'trickle_upgrade')]
    for cert, host, expected, mode in tests:
        with Server(directory, cert, mode) as server:
            start = time.monotonic()
            result = subprocess.run([str(client), host, str(server.port), str(int(expected))],
                                    env=env, capture_output=True, text=True, timeout=12)
            print(cert, host, mode, result.stdout.strip(), flush=True)
            assert result.returncode == 0, result.stderr
            assert not server.errors, server.errors
            if mode == 'success' and not expected:
                assert not server.requests, 'unverified peer received upgrade'
            if expected and host == 'localhost':
                assert server.names == ['localhost']
            if expected and host != 'localhost':
                assert server.names == [None]
            if mode != 'success':
                assert time.monotonic()-start < 7
    with Server(directory, 'untrusted') as server:
        result = subprocess.run([str(client), 'localhost', str(server.port), '1', str(directory/'other_ca.pem')],
                                env=env, capture_output=True, text=True, timeout=10)
        assert result.returncode == 0, result.stderr
        print('PASS additional CA trust', result.stdout.strip(), flush=True)
    with Server(directory, 'untrusted') as server:
        result = subprocess.run([str(client), 'localhost', str(server.port), '0', 'repeat'],
                                env=env, capture_output=True, text=True, timeout=20)
        assert result.returncode == 0, result.stderr
        assert not server.requests
        print('PASS 50 rejected TLS connections, no descriptor growth', flush=True)


def demo(directory, binary, port):
    env = environment(directory/'ca.pem')
    seed = directory/'seed'
    with Server(directory, 'valid', 'demo') as server:
        with DemoServer(binary, port) as instance:
            assert instance.get_json('jo')['wss'] == 1  # fresh installation
            legacy = directory/'legacy'
            shutil.copytree(instance.temp_dir.name, legacy)
            with (legacy/'iopts.dat').open('r+b') as options:
                options.truncate((legacy/'iopts.dat').stat().st_size-1)
            assert instance.get_json('co', {'wss': 0})['result'] == 1
            otc = json.dumps({'en':1, 'token':'OT'+'0'*30, 'server':'localhost', 'port':server.port})
            assert instance.get_json('co', {'otc': otc})['result'] == 1
            assert instance.get_json('jo')['wss'] == 0
            assert instance.get_json('co', {'wss': 1})['result'] == 1
            assert instance.get_json('co', {'otc': otc})['result'] == 1
            assert instance.get_json('jo')['wss'] == 1
            assert instance.get_json('co', {'wss': 2})['result'] != 1
            shutil.copytree(instance.temp_dir.name, seed)
        with DemoServer(binary, port, seed, env) as instance:
            assert instance.get_json('jo')['wss'] == 1
            end = time.monotonic()+8
            while not server.responses and time.monotonic()<end:
                time.sleep(.05)
            assert server.responses, server.errors
            response = server.responses[0]
            assert response.startswith(b'RES: 0001\r\n'), response[:40]
            # The proxy forwards an HTTP response with the usual JSON body.
            assert json.loads(response.split(b'\r\n\r\n', 1)[1])['otcwss'] == 1
            assert instance.get_json('jc')['otcwss'] == 1
            assert instance.get_json('cm', {'sid':0,'en':1,'t':3})['result'] == 1
            end = time.monotonic()+6
            while not instance.get_json('jc')['lrun'][2] and time.monotonic()<end:
                time.sleep(.05)
            assert instance.get_json('jc')['lrun'][2] == 3
            print('PASS DEMO secure local/OTC request, saved preference and valid response', flush=True)
        outage_port = server.port
    with DemoServer(binary, port, legacy, env) as instance:
        assert instance.get_json('jo')['wss'] == 0
    plain_seed = directory/'plain'
    shutil.copytree(seed,plain_seed)
    with (plain_seed/'iopts.dat').open('r+b') as options:
        options.seek(-1,2)
        assert options.read(1)==b'\x01'
        options.seek(-1,2)
        options.write(b'\x00')
    for mode, settings in [('silent_tls', seed), ('plain_silent_upgrade', plain_seed)]:
        with Server(directory, 'valid', mode, outage_port) as server, DemoServer(binary, port, settings, env) as instance:
            # Start a timed run before the initial jittered cloud attempt.
            assert instance.get_json('cm', {'sid':0,'en':1,'t':5})['result'] == 1
            start = time.monotonic()
            assert server.accepted.wait(7)
            # Sample with normal HTTP timeout while TLS blocks the main loop.
            timed_out = False
            try:
                instance.get_json('js')
            except (OSError, TimeoutError):
                timed_out = True
            end = time.monotonic()+20
            while True:
                try:
                    status = instance.get_json('js')
                    if not status['sn'][0] and instance.get_json('jc')['lrun'][2]:
                        break
                except OSError:
                    pass
                assert time.monotonic()<end
                time.sleep(.05)
            print('DEMO', mode, ': HTTP timeout=',timed_out,
                  'first observed off after seconds=',round(time.monotonic()-start,2),
                  'logged run duration=',instance.get_json('jc')['lrun'][2],
                  'loop_max_ms=',instance.get_json('db')['loop_max_ms'], flush=True)
            if mode == 'silent_tls':
                server.mode = 'demo'
                deadline = time.monotonic()+15
                while not server.responses and time.monotonic()<deadline:
                    time.sleep(.05)
                assert server.responses, server.errors
                assert instance.get_json('jc')['otcwss'] == 1
                print('PASS WSS reconnect and valid OTC response after silent TLS outage', flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--binary', default='./OpenSprinkler')
    parser.add_argument('--port', type=int, default=18080)
    parser.add_argument('--transport-only', action='store_true')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='os-linux-wss-') as tmp:
        directory = Path(tmp)
        ca = certificate(directory,'ca',[])
        other = certificate(directory,'other_ca',[])
        for name, dns, ips, issuer, start, end in [
            ('valid',['localhost'],['127.0.0.1'],ca,-1,30), ('wrong',['wrong.example'],[],ca,-1,30),
            ('dns_only',['localhost'],[],ca,-1,30), ('expired',['localhost'],[],ca,-3,-2),
            ('future',['localhost'],[],ca,2,3), ('untrusted',['localhost'],[],other,-1,30)]:
            certificate(directory,name,dns,ips,issuer,start,end)
        tiny = ROOT/'external/TinyWebsockets/tiny_websockets_lib'
        client = directory/'client'
        subprocess.run(['g++','-std=c++14','-O1','-g','-fsanitize=address,undefined','-fno-pie','-no-pie','-include','cstdint','-include','string.h',
                        '-I'+str(tiny/'include'),str(ROOT/'tests/linux_wss_client_test.cpp'),
                        *map(str,(tiny/'src').glob('*.cpp')),'-lssl','-lcrypto','-pthread','-o',str(client)],check=True)
        matrix(directory,client)
        if not args.transport_only:
            demo(directory,Path(args.binary).resolve(),args.port)


if __name__ == '__main__':
    main()
