#!/usr/bin/env python3

import argparse
import hashlib
import json
import socket
import struct
import threading
import time


records = {}
records_lock = threading.Lock()


def read_command(conn):
    buffered = bytearray()
    while b"\n" not in buffered:
        chunk = conn.recv(4096)
        if not chunk:
            raise ValueError("connection closed before command")
        buffered.extend(chunk)
        if len(buffered) > 4096:
            raise ValueError("command is too long")
    line, remainder = bytes(buffered).split(b"\n", 1)
    fields = line.decode("ascii").split()
    if len(fields) < 2 or fields[0] != "MODE":
        raise ValueError("invalid command")
    session = fields[2] if len(fields) >= 3 else ""
    return fields[1], session, remainder


def read_to_fin(conn, initial=b""):
    body = bytearray(initial)
    while True:
        chunk = conn.recv(65536)
        if not chunk:
            return bytes(body)
        body.extend(chunk)


def save_record(session, body):
    if not session:
        return
    record = {"bytes": len(body), "sha256": hashlib.sha256(body).hexdigest()}
    with records_lock:
        records[session] = record


def send_large(conn, length):
    pattern = b"0123456789abcdef"
    block = pattern * 4096
    remaining = length
    while remaining:
        chunk = block[: min(len(block), remaining)]
        conn.sendall(chunk)
        remaining -= len(chunk)


def handle(conn):
    try:
        mode, session, initial = read_command(conn)
        if mode == "health":
            conn.sendall(b"OK")
        elif mode == "echo":
            if initial:
                conn.sendall(initial)
            while True:
                chunk = conn.recv(65536)
                if not chunk:
                    break
                conn.sendall(chunk)
        elif mode == "reply-after-fin":
            save_record(session, read_to_fin(conn, initial))
            conn.sendall(b"response")
        elif mode == "server-half-close":
            conn.sendall(b"server-half-close")
            conn.shutdown(socket.SHUT_WR)
            save_record(session, read_to_fin(conn, initial))
        elif mode == "rst":
            conn.sendall(b"before-reset")
            time.sleep(0.05)
            conn.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
        elif mode == "stall":
            time.sleep(30)
        elif mode.startswith("large-stream:"):
            length = int(mode.split(":", 1)[1])
            send_error = []

            def send_response():
                try:
                    send_large(conn, length)
                except OSError as err:
                    send_error.append(err)

            sender = threading.Thread(target=send_response)
            sender.start()
            save_record(session, read_to_fin(conn, initial))
            sender.join()
            if send_error:
                raise send_error[0]
            conn.shutdown(socket.SHUT_WR)
        elif mode.startswith("query:"):
            query_session = mode.split(":", 1)[1]
            with records_lock:
                record = records.get(query_session)
            if record is None:
                conn.sendall(b"null")
            else:
                conn.sendall(json.dumps(record, sort_keys=True, separators=(",", ":")).encode())
        else:
            raise ValueError("unknown mode")
    except (OSError, ValueError):
        pass
    finally:
        conn.close()


def serve_udp(listen, port):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as listener:
        listener.bind((listen, port))
        while True:
            datagram, peer = listener.recvfrom(65535)
            listener.sendto(datagram, peer)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--listen", default="0.0.0.0")
    parser.add_argument("--port", type=int, default=9443)
    parser.add_argument("--udp-port", type=int, default=9444)
    args = parser.parse_args()

    threading.Thread(target=serve_udp, args=(args.listen, args.udp_port), daemon=True).start()

    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as listener:
        listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        listener.bind((args.listen, args.port))
        listener.listen(128)
        while True:
            conn, _ = listener.accept()
            threading.Thread(target=handle, args=(conn,), daemon=True).start()


if __name__ == "__main__":
    main()
