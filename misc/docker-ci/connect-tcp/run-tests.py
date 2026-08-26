#!/usr/bin/env python3

import hashlib
import json
import os
import re
import select
import socket
import ssl
import subprocess
import sys
import time


RESOURCE_HOST = "mock-private-resource"
RESOURCE_IP = "172.31.0.10"
RESOURCE_PORT = 9443
RESOURCE_UDP_PORT = 9444
PROXY_HOST = "proxy"
LARGE_STREAM_SIZE = 2 * 1024 * 1024


def fail(message, completed=None):
    print(f"not ok - {message}", file=sys.stderr)
    if completed is not None:
        print(f"exit: {completed.returncode}", file=sys.stderr)
        print(f"stdout: {summarize_blob(completed.stdout)}", file=sys.stderr)
        print(f"stderr: {summarize_blob(completed.stderr)}", file=sys.stderr)
    raise SystemExit(1)


def summarize_blob(blob):
    prefix = blob[:64].hex()
    suffix = blob[-64:].hex() if len(blob) > 64 else ""
    return f"length={len(blob)} sha256={hashlib.sha256(blob).hexdigest()} prefix={prefix} suffix={suffix}"


def encode_quicint(value):
    if value < 0 or value > (1 << 62) - 1:
        raise ValueError(value)
    if value < 1 << 6:
        return value.to_bytes(1, "big")
    if value < 1 << 14:
        return (value | 0x4000).to_bytes(2, "big")
    if value < 1 << 30:
        return (value | 0x80000000).to_bytes(4, "big")
    return (value | 0xC000000000000000).to_bytes(8, "big")


def assert_client_isolated():
    try:
        socket.getaddrinfo(RESOURCE_HOST, RESOURCE_PORT, type=socket.SOCK_STREAM)
    except socket.gaierror:
        pass
    else:
        fail("client resolved the private resource name")

    try:
        with socket.create_connection((RESOURCE_IP, RESOURCE_PORT), timeout=1):
            pass
    except OSError:
        pass
    else:
        fail("client reached the private TCP resource address directly")

    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
            udp.settimeout(1)
            udp.sendto(b"isolation-probe", (RESOURCE_IP, RESOURCE_UDP_PORT))
            udp.recvfrom(64)
    except OSError:
        pass
    else:
        fail("client reached the private UDP resource address directly")

    print("ok - client cannot resolve or directly reach the private TCP or UDP resource")


def connect_options(protocol):
    if protocol == "h1":
        return ["-k", "-x", f"http://{PROXY_HOST}:8080"]
    if protocol == "h2":
        return ["-k", "-2", "100", "-x", f"https://{PROXY_HOST}:8443"]
    if protocol == "h3":
        return ["-k", "-3", "100", "-x", f"https://{PROXY_HOST}:8443"]
    raise ValueError(protocol)


def run_connect(protocol, session, body, command="reply-after-fin", timeout=20):
    options = connect_options(protocol)

    request = f"MODE {command} {session}\n".encode() + body
    argv = ["/opt/connect-tcp/h2o-httpclient", *options, "-m", "CONNECT", f"{RESOURCE_HOST}:{RESOURCE_PORT}"]
    completed = subprocess.run(argv, input=request, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=timeout)
    if completed.returncode != 0:
        fail(f"{protocol} CONNECT failed", completed)
    status_line = completed.stderr.splitlines()[0] if completed.stderr else b""
    if re.match(rb"^HTTP/\S+ 200(?: |$)", status_line) is None:
        fail(f"{protocol} CONNECT did not return 200", completed)
    return completed


def assert_reply_after_fin():
    for protocol in ("h1", "h2", "h3"):
        completed = run_connect(protocol, protocol, b"hello")
        if completed.stdout != b"response":
            fail(f"{protocol} lost the response sent after client FIN", completed)
        print(f"ok - {protocol} forwards client FIN and retains the reverse stream")


def assert_resource_records():
    expected_hash = hashlib.sha256(b"hello").hexdigest()
    for session in ("h1", "h2", "h3"):
        record = wait_for_resource_record(session)
        if record != {"bytes": 5, "sha256": expected_hash}:
            fail(f"resource recorded unexpected data for {session}")
    print("ok - proxy reached the resource and all session byte counts and hashes match")


def assert_resource_half_close_and_reset():
    upload = b"after-server-fin"
    expected_record = {"bytes": len(upload), "sha256": hashlib.sha256(upload).hexdigest()}

    for protocol in ("h1", "h2", "h3"):
        session = f"server-half-close-{protocol}"
        completed = run_connect(protocol, session, upload, command="server-half-close")
        if completed.stdout != b"server-half-close":
            fail(f"{protocol} lost the resource half-close response", completed)
        record = wait_for_resource_record(session)
        if record != expected_record:
            fail(f"resource record did not match {protocol} server-half-close input")
        print(f"ok - {protocol} delivered the response and matched the target record")

    # Leave data unread by the resource so that SO_LINGER produces a deterministic reset instead of racing with a clean FIN.
    request = b"MODE rst reset-h1\n" + b"x" * (128 * 1024)
    with socket.create_connection((PROXY_HOST, 8080), timeout=20) as conn:
        assert_h1_reset_after_connect(conn, request, "h1")

    request = b"MODE rst reset-h1-tls\n" + b"x" * (128 * 1024)
    tls_context = ssl.create_default_context()
    tls_context.check_hostname = False
    tls_context.verify_mode = ssl.CERT_NONE
    tls_context.set_alpn_protocols(["http/1.1"])
    with socket.create_connection((PROXY_HOST, 8443), timeout=20) as raw_conn:
        with tls_context.wrap_socket(raw_conn, server_hostname=PROXY_HOST, suppress_ragged_eofs=False) as conn:
            if conn.selected_alpn_protocol() != "http/1.1":
                fail("https h1 CONNECT did not negotiate http/1.1")
            assert_h1_reset_after_connect(conn, request, "https h1", tls=True)
    print("ok - h1 propagates a resource reset as failure over cleartext and TLS")

    for protocol in ("h2", "h3"):
        request = f"MODE rst reset-{protocol}\n".encode() + b"x" * (128 * 1024)
        argv = [
            "/opt/connect-tcp/h2o-httpclient",
            *connect_options(protocol),
            "-m",
            "CONNECT",
            f"{RESOURCE_HOST}:{RESOURCE_PORT}",
        ]
        completed = subprocess.run(argv, input=request, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=20)
        status_line = completed.stderr.splitlines()[0] if completed.stderr else b""
        if re.match(rb"^HTTP/\S+ 200(?: |$)", status_line) is None:
            fail(f"{protocol} reset test did not establish CONNECT", completed)
        if completed.returncode == 0:
            fail(f"{protocol} treated a resource reset as a clean FIN", completed)
        print(f"ok - {protocol} propagates a resource reset as failure")


def assert_h1_reset_after_connect(conn, request, label, tls=False):
    conn.sendall(f"CONNECT {RESOURCE_HOST}:{RESOURCE_PORT} HTTP/1.1\r\nHost: {RESOURCE_HOST}:{RESOURCE_PORT}\r\n\r\n".encode())
    response = bytearray()
    while b"\r\n\r\n" not in response:
        chunk = conn.recv(4096)
        if not chunk:
            fail(f"{label} CONNECT closed before returning response headers")
        response.extend(chunk)
    if re.match(rb"^HTTP/1\.[01] 200(?: |\r)", response) is None:
        fail(f"{label} CONNECT did not return 200 before the resource reset")

    try:
        conn.sendall(request)
        if not tls:
            conn.shutdown(socket.SHUT_WR)
        while conn.recv(65536):
            pass
    except ssl.SSLZeroReturnError:
        fail(f"{label} treated a resource reset as a clean TLS EOF")
    except (ssl.SSLError, ConnectionResetError, BrokenPipeError):
        return
    fail(f"{label} treated a resource reset as a clean FIN")


def wait_for_resource_record(session, timeout=5):
    deadline = time.monotonic() + timeout
    while True:
        completed = run_connect("h1", f"query-{session}", b"", command=f"query:{session}")
        try:
            record = json.loads(completed.stdout)
        except (UnicodeDecodeError, json.JSONDecodeError):
            fail(f"resource returned an invalid record for {session}", completed)
        if record is not None:
            return record
        if time.monotonic() >= deadline:
            fail(f"resource did not publish a record for {session}", completed)
        time.sleep(0.05)


def run_connect_udp(protocol, payload):
    if protocol == "h2":
        options = ["-2", "100"]
    elif protocol == "h3":
        options = ["-3", "100"]
    elif protocol == "h3-capsule":
        options = ["--no-http3-datagram", "-3", "100"]
    else:
        raise ValueError(protocol)

    capsule = encode_quicint(0) + encode_quicint(len(payload) + 1) + b"\0" + payload
    url = f"https://{PROXY_HOST}:8443/.well-known/masque/udp/{RESOURCE_HOST}/{RESOURCE_UDP_PORT}/"
    argv = ["/opt/connect-tcp/h2o-httpclient", "--upgrade", "connect-udp", "-k", *options, "-m", "CONNECT", url]
    process = subprocess.Popen(argv, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    process.stdin.write(capsule)
    process.stdin.flush()

    received = bytearray()
    deadline = time.monotonic() + 30
    while len(received) < len(capsule):
        remaining = deadline - time.monotonic()
        if remaining <= 0 or not select.select([process.stdout], [], [], remaining)[0]:
            break
        chunk = os.read(process.stdout.fileno(), len(capsule) - len(received))
        if not chunk:
            break
        received.extend(chunk)

    process.stdin.close()
    process.stdin = None
    try:
        stdout_tail, stderr = process.communicate(timeout=10)
    except subprocess.TimeoutExpired:
        process.kill()
        stdout_tail, stderr = process.communicate()
    completed = subprocess.CompletedProcess(argv, process.returncode, bytes(received) + stdout_tail, stderr)
    if completed.returncode != 0:
        fail(f"{protocol} CONNECT-UDP failed", completed)
    status_line = completed.stderr.splitlines()[0] if completed.stderr else b""
    if re.match(rb"^HTTP/\S+ 200(?: |$)", status_line) is None:
        fail(f"{protocol} CONNECT-UDP did not return 200", completed)
    if completed.stdout != capsule:
        fail(f"{protocol} CONNECT-UDP corrupted the datagram", completed)


def assert_udp_payloads():
    run_connect_udp("h2", b"u" * 2048)
    print("ok - h2 stream Capsules proxy a 2048-byte UDP datagram across a 1500-byte MTU network")
    run_connect_udp("h2", bytes(range(256)) * 234 + bytes(range(96)))
    print("ok - h2 stream Capsules proxy a 60000-byte UDP datagram")
    run_connect_udp("h3", b"q" * 1200)
    print("ok - h3 QUIC DATAGRAM proxies a 1200-byte UDP datagram within the negotiated limit")
    run_connect_udp("h3-capsule", bytes(range(256)) * 234 + bytes(range(96)))
    print("ok - h3 stream Capsules reliably proxy a 60000-byte UDP datagram")


def assert_large_bidirectional_streams():
    upload = bytes(range(256)) * (LARGE_STREAM_SIZE // 256)
    expected_download = b"0123456789abcdef" * (LARGE_STREAM_SIZE // 16)
    upload_record = {"bytes": len(upload), "sha256": hashlib.sha256(upload).hexdigest()}

    for protocol in ("h2", "h3"):
        session = f"large-{protocol}"
        completed = run_connect(
            protocol,
            session,
            upload,
            command=f"large-stream:{LARGE_STREAM_SIZE}",
            timeout=60,
        )
        if len(completed.stdout) != len(expected_download) or hashlib.sha256(completed.stdout).digest() != hashlib.sha256(
            expected_download
        ).digest():
            fail(f"{protocol} corrupted the large reverse stream", completed)
        print(f"ok - {protocol} proxies a 2 MiB bidirectional stream and preserves half-close")

        record = wait_for_resource_record(session)
        if record != upload_record:
            fail(f"{protocol} corrupted the large upload: expected {upload_record}, got {record}")

    print("ok - resource byte counts and hashes match for both large uploads")


def main():
    assert_client_isolated()
    assert_reply_after_fin()
    assert_resource_records()
    assert_resource_half_close_and_reset()
    assert_large_bidirectional_streams()
    assert_udp_payloads()
    print("1..18")


if __name__ == "__main__":
    main()
