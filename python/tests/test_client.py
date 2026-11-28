"""Tests the request client against a scripted server."""

import threading

import pytest
import zmq

from peerbus import (
    PROTOCOL_VERSION,
    RemoteError,
    RequestClient,
    RequestTimeoutError,
    UnavailableError,
)
from peerbus.v1 import envelope_pb2


class ScriptedServer:
    """A ROUTER socket that answers one request with the given messages."""

    def __init__(self, respond):
        """``respond(request)`` returns a list of [envelope, payload] frames."""
        self._respond = respond
        self._context = zmq.Context()
        self._socket = self._context.socket(zmq.ROUTER)
        self._socket.linger = 0
        port = self._socket.bind_to_random_port("tcp://127.0.0.1")
        self.address = f"tcp://127.0.0.1:{port}"
        self.requests = []
        self._thread = threading.Thread(target=self._run)

    def _run(self):
        if not self._socket.poll(5_000):
            return
        identity, envelope, payload = self._socket.recv_multipart()
        request = envelope_pb2.Envelope.FromString(envelope)
        self.requests.append((request, payload))
        for frames in self._respond(request):
            self._socket.send_multipart([identity, *frames])

    def __enter__(self):
        self._thread.start()
        return self

    def __exit__(self, *exc_info):
        self._thread.join()
        self._context.destroy(linger=0)


def reply_to(request, payload=b"", **changes):
    fields = {
        "protocol_version": PROTOCOL_VERSION,
        "kind": envelope_pb2.KIND_REPLY,
        "id": request.id,
        "source_service": "scripted",
        "source_instance": "0" * 32,
        "subject": request.subject,
        "content_type": "text/plain",
        **changes,
    }
    return [envelope_pb2.Envelope(**fields).SerializeToString(), payload]


def test_sends_a_request_and_returns_the_reply():
    with ScriptedServer(lambda request: [reply_to(request, b"pong")]) as server:
        with RequestClient(server.address, "tester") as client:
            reply = client.request(
                "ping", b"data", content_type="text/plain", timeout=5
            )

    assert reply.payload == b"pong"
    assert reply.content_type == "text/plain"
    assert reply.source_service == "scripted"

    [(request, payload)] = server.requests
    assert request.protocol_version == PROTOCOL_VERSION
    assert request.kind == envelope_pb2.KIND_REQUEST
    assert request.id == 1
    assert request.source_service == "tester"
    assert len(request.source_instance) == 32
    assert request.subject == "ping"
    assert request.content_type == "text/plain"
    assert 0 < request.timeout_ms <= 5_000
    assert payload == b"data"


def test_raises_the_error_reported_by_the_receiver():
    def respond(request):
        error = envelope_pb2.Error(
            code=envelope_pb2.ERROR_CODE_BUSY, message="try later"
        )
        return [reply_to(request, error=error)]

    with ScriptedServer(respond) as server:
        with RequestClient(server.address, "tester") as client:
            with pytest.raises(RemoteError, match="try later") as raised:
                client.request("ping", timeout=5)

    assert raised.value.code == envelope_pb2.ERROR_CODE_BUSY


def test_ignores_messages_that_are_not_the_reply():
    def respond(request):
        return [
            [b"lonely"],
            [b"\xff\xff\xff", b""],
            reply_to(request, b"old", id=request.id + 1),
            reply_to(request, b"old", protocol_version=PROTOCOL_VERSION + 1),
            reply_to(request, b"old", kind=envelope_pb2.KIND_EVENT),
            reply_to(request, b"right"),
        ]

    with ScriptedServer(respond) as server:
        with RequestClient(server.address, "tester") as client:
            assert client.request("ping", timeout=5).payload == b"right"


def test_times_out_when_the_server_does_not_reply():
    with ScriptedServer(lambda request: []) as server:
        with RequestClient(server.address, "tester") as client:
            with pytest.raises(RequestTimeoutError):
                client.request("ping", timeout=1)

    assert len(server.requests) == 1


def test_is_unavailable_when_nothing_listens():
    # Bind and release a port, so that nothing listens on it.
    with zmq.Context() as context, context.socket(zmq.ROUTER) as socket:
        port = socket.bind_to_random_port("tcp://127.0.0.1")

    with RequestClient(f"tcp://127.0.0.1:{port}", "tester") as client:
        with pytest.raises(UnavailableError):
            client.request("ping", timeout=0.2)
