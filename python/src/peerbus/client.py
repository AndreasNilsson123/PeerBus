"""Sends requests to a server at a fixed address."""

import itertools
import math
import secrets
import time
from dataclasses import dataclass

import zmq
from google.protobuf.message import DecodeError

from peerbus.errors import RemoteError, RequestTimeoutError, UnavailableError
from peerbus.protocol import PROTOCOL_VERSION
from peerbus.v1 import envelope_pb2

_MAX_TIMEOUT_MS = 2**32 - 1


@dataclass(frozen=True)
class Reply:
    payload: bytes
    content_type: str
    source_service: str
    source_instance: str


class RequestClient:
    """A connection to one server.

    Like the ZeroMQ socket it owns, a client must be used from one thread at a
    time. Milestone M2 replaces this class with a node.
    """

    def __init__(self, address: str, service: str) -> None:
        """Connects to ``address``. ``service`` is the name of the caller."""
        self._service = service
        self._instance = secrets.token_hex(16)
        self._ids = itertools.count(1)
        self._context = zmq.Context()
        try:
            self._socket = self._context.socket(zmq.DEALER)
            # Do not delay close() for messages that cannot be delivered.
            self._socket.linger = 0
            # Queue nothing until connected, so that a request that fails with
            # UnavailableError is never delivered later.
            self._socket.immediate = 1
            self._socket.connect(address)
        except BaseException:
            self._context.destroy(linger=0)
            raise

    def request(
        self,
        operation: str,
        payload: bytes = b"",
        *,
        content_type: str = "application/octet-stream",
        timeout: float = 1.0,
    ) -> Reply:
        """Sends a request and waits up to ``timeout`` seconds for the reply.

        The request is never retried.
        """
        deadline = time.monotonic() + timeout
        if not self._wait(zmq.POLLOUT, deadline):
            raise UnavailableError(f"no connection within {timeout} s")

        remaining_ms = math.ceil((deadline - time.monotonic()) * 1000)
        request = envelope_pb2.Envelope(
            protocol_version=PROTOCOL_VERSION,
            kind=envelope_pb2.KIND_REQUEST,
            id=next(self._ids),
            source_service=self._service,
            source_instance=self._instance,
            subject=operation,
            content_type=content_type,
            timeout_ms=min(max(remaining_ms, 1), _MAX_TIMEOUT_MS),
        )
        try:
            self._socket.send_multipart(
                [request.SerializeToString(), payload], flags=zmq.DONTWAIT
            )
        except zmq.Again:
            raise UnavailableError("the connection was lost") from None

        while self._wait(zmq.POLLIN, deadline):
            frames = self._socket.recv_multipart()
            reply = _parse_reply(frames, request.id)
            if reply is None:
                continue
            if reply.HasField("error"):
                raise RemoteError(reply.error.code, reply.error.message)
            return Reply(
                payload=frames[1],
                content_type=reply.content_type,
                source_service=reply.source_service,
                source_instance=reply.source_instance,
            )
        raise RequestTimeoutError(f"no reply within {timeout} s")

    def close(self) -> None:
        self._context.destroy(linger=0)

    def __enter__(self) -> "RequestClient":
        return self

    def __exit__(self, *exc_info: object) -> None:
        self.close()

    def _wait(self, event: int, deadline: float) -> bool:
        """Waits for a socket event. Returns False once the deadline passes."""
        while (remaining := deadline - time.monotonic()) > 0:
            if self._socket.poll(math.ceil(remaining * 1000), event):
                return True
        return False


def _parse_reply(
    frames: list[bytes], request_id: int
) -> envelope_pb2.Envelope | None:
    """Returns the envelope if the frames are the reply to ``request_id``.

    Anything else is dropped, including late replies to earlier requests.
    """
    if len(frames) != 2:
        return None
    try:
        envelope = envelope_pb2.Envelope.FromString(frames[0])
    except DecodeError:
        return None
    if (
        envelope.protocol_version != PROTOCOL_VERSION
        or envelope.kind != envelope_pb2.KIND_REPLY
        or envelope.id != request_id
    ):
        return None
    return envelope
