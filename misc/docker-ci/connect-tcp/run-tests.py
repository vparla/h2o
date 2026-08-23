#!/usr/bin/env python3

import hashlib
import json
import re
import socket
import subprocess
import sys


RESOURCE_HOST = "mock-tcp-private-resource"
RESOURCE_IP = "172.31.0.10"
RESOURCE_PORT = 9443
PROXY_HOST = "proxy"


def fail(message, completed=None):
    print(f"not ok - {message}", file=sys.stderr)
    if completed is not None:
        print(f"exit: {completed.returncode}", file=sys.stderr)
        print(f"stdout: {completed.stdout!r}", file=sys.stderr)
        print(f"stderr: {completed.stderr!r}", file=sys.stderr)
    raise SystemExit(1)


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
        fail("client reached the private resource address directly")

    print("ok - client cannot resolve or directly reach the private resource")


def run_connect(protocol, session, body, command="reply-after-fin"):
    if protocol == "h1":
        options = ["-k", "-x", f"http://{PROXY_HOST}:8080"]
    elif protocol == "h2":
        options = ["-k", "-2", "100", "-x", f"https://{PROXY_HOST}:8443"]
    elif protocol == "h3":
        options = ["-k", "-3", "100", "-x", f"https://{PROXY_HOST}:8443"]
    else:
        raise ValueError(protocol)

    request = f"MODE {command} {session}\n".encode() + body
    argv = ["/opt/connect-tcp/h2o-httpclient", *options, "-m", "CONNECT", f"{RESOURCE_HOST}:{RESOURCE_PORT}"]
    completed = subprocess.run(argv, input=request, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=20)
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
        completed = run_connect("h1", f"query-{session}", b"", command=f"query:{session}")
        try:
            record = json.loads(completed.stdout)
        except (UnicodeDecodeError, json.JSONDecodeError):
            fail(f"resource returned an invalid record for {session}", completed)
        if record != {"bytes": 5, "sha256": expected_hash}:
            fail(f"resource recorded unexpected data for {session}", completed)
    print("ok - proxy reached the resource and all session byte counts and hashes match")


def main():
    assert_client_isolated()
    assert_reply_after_fin()
    assert_resource_records()
    print("1..5")


if __name__ == "__main__":
    main()
