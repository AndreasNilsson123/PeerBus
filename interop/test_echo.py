"""Python client against the C++ echo server.

Set PEERBUS_ECHO_SERVER to the server program if it is not in the default build
directory.
"""

import contextlib
import os
import subprocess
import sys
import threading
from pathlib import Path

import pytest
import zmq

from peerbus import (
    PROTOCOL_VERSION,
    ErrorCode,
    Node,
    RemoteError,
    UnavailableError,
)
from peerbus.v1 import envelope_pb2

REPOSITORY = Path(__file__).resolve().parents[1]


def server_program() -> Path:
    configured = os.environ.get("PEERBUS_ECHO_SERVER")
    if configured:
        path = Path(configured)
    else:
        windows = sys.platform == "win32"
        preset = "windows-debug" if windows else "linux-debug"
        name = "peerbus_echo_server" + (".exe" if windows else "")
        path = REPOSITORY / "build" / preset / "examples" / "echo" / name
    if not path.is_file():
        pytest.fail(f"echo server not found: {path}. Build the C++ code first.")
    return path.resolve()


@pytest.fixture(scope="module")
def address():
    """Starts the server on a free port and returns its address."""
    process = subprocess.Popen(
        [str(server_program()), "tcp://127.0.0.1:*"],
        stdout=subprocess.PIPE,
        text=True,
    )
    # Stops a server that hangs before printing its address.
    watchdog = threading.Timer(10, process.kill)
    watchdog.start()
    try:
        line = process.stdout.readline().strip()
        watchdog.cancel()
        prefix = "listening on "
        assert line.startswith(prefix), f"unexpected server output: {line!r}"
        yield line.removeprefix(prefix)
    finally:
        watchdog.cancel()
        process.kill()
        process.wait(timeout=10)
        process.stdout.close()


@contextlib.contextmanager
def client_of(address):
    """A started node that knows the echo server."""
    with Node("interop") as node:
        node.add_peer("echo-server", address)
        node.start()
        yield node


def call(client, operation, payload=b"", **options):
    options.setdefault("timeout", 5)
    return client.request("echo-server", operation, payload, **options)


@pytest.mark.parametrize(
    "payload",
    [b"hello", b"", bytes(range(256)), b"x" * 1_000_000],
    ids=["text", "empty", "binary", "large"],
)
def test_server_echoes_the_payload(address, payload):
    with client_of(address) as client:
        reply = call(client, "echo", payload, content_type="test/bytes")

    assert reply.payload == payload
    assert reply.content_type == "test/bytes"
    assert reply.source_service == "echo-server"
    assert len(reply.source_instance) == 32


def test_server_answers_consecutive_requests(address):
    with client_of(address) as client:
        for number in range(100):
            payload = str(number).encode()
            assert call(client, "echo", payload).payload == payload


def test_server_reports_an_unknown_operation(address):
    with client_of(address) as client:
        with pytest.raises(RemoteError) as raised:
            call(client, "missing")

    assert raised.value.code == ErrorCode.NOT_FOUND


def test_server_survives_invalid_messages(address):
    valid = envelope_pb2.Envelope(
        protocol_version=PROTOCOL_VERSION,
        kind=envelope_pb2.KIND_REQUEST,
        id=1,
        subject="echo",
    )
    with zmq.Context() as context, context.socket(zmq.DEALER) as socket:
        socket.linger = 0
        socket.connect(address)
        socket.send(b"lonely")
        socket.send_multipart([b"\xff\xff\xff", b""])
        socket.send_multipart([b"", b"", b""])
        socket.send_multipart([valid.SerializeToString(), b"alive"])

        # One connection keeps its order, so this reply arrives only after the
        # server has dealt with the invalid messages.
        assert socket.poll(5_000), "no reply"
        assert socket.recv_multipart()[1] == b"alive"


def test_client_is_unavailable_without_a_server():
    with zmq.Context() as context, context.socket(zmq.ROUTER) as socket:
        port = socket.bind_to_random_port("tcp://127.0.0.1")

    with client_of(f"tcp://127.0.0.1:{port}") as client:
        with pytest.raises(UnavailableError):
            call(client, "echo", timeout=0.5)
