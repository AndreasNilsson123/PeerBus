"""A member of the mesh that sends and answers requests."""

import itertools
import logging
import math
import re
import secrets
import threading
import time
from collections import deque
from collections.abc import Callable
from concurrent.futures import Future
from dataclasses import dataclass, field
from enum import Enum, auto
from functools import partial

import zmq
from google.protobuf.message import DecodeError

from peerbus.callback_queue import CallbackQueue
from peerbus.errors import (
    ErrorCode,
    RemoteError,
    RequestTimeoutError,
    UnavailableError,
)
from peerbus.message import Message, Reply
from peerbus.protocol import DEFAULT_MAX_PAYLOAD, PROTOCOL_VERSION
from peerbus.v1 import envelope_pb2

_LOG = logging.getLogger("peerbus")

# Returns the reply to a request.
Handler = Callable[[Message], Message]

# The longest timeout the protocol can carry.
_MAX_TIMEOUT_MS = 2**32 - 1
# The longest single wait. ZeroMQ takes it as a long, 32 bits on Windows.
_MAX_WAIT_MS = 60_000
# How long closing may wait for replies that are still being sent.
_LINGER_MS = 500
# Messages read from one socket before the others get a turn.
_BATCH = 100
# Every node has its own ZeroMQ context, so the name need not be unique.
_WAKE_ADDRESS = "inproc://wake"
# One or more segments separated by "."
_NAME = re.compile(r"[a-z0-9-]+(?:\.[a-z0-9-]+)*")


class _State(Enum):
    CREATED = auto()
    RUNNING = auto()
    STOPPED = auto()


@dataclass
class _Pending:
    """A request that waits to be sent, or for its reply."""

    service: str
    request: envelope_pb2.Envelope
    payload: bytes
    deadline: float
    future: "Future[Reply]"
    sent: bool = False


@dataclass
class _Service:
    # Address to socket. A socket is created when the first request needs it.
    peers: dict[str, zmq.Socket | None] = field(default_factory=dict)
    # The peer to try first for the next request.
    next: int = 0


class Node:
    """A member of the mesh. It answers requests and sends them.

    A node runs one thread that does all networking and one that runs
    handlers, one at a time.

    Call ``serve``, ``start`` and ``stop`` from the thread that owns the node.
    The other methods may be called from any thread, including from handlers.

    Service and operation names are one or more segments separated by ".", each
    made of a-z, 0-9 and "-". Methods that take a name raise ``ValueError``
    for any other.

    Dropped messages (warnings) and handler failures (errors) are reported to
    the ``peerbus`` logger of the ``logging`` module.
    """

    def __init__(
        self,
        service: str,
        *,
        address: str = "tcp://127.0.0.1:*",
        queue_capacity: int = 1000,
        max_payload: int = DEFAULT_MAX_PAYLOAD,
    ) -> None:
        """Creates a node. Nothing happens until ``start``.

        ``service`` is the logical name shared by all instances of this
        program. The node accepts requests on ``address``; a port of ``*``
        picks a free one. If more than ``queue_capacity`` requests wait for the
        callback thread, further ones are answered with ``ErrorCode.BUSY``. The
        node sends payloads of at most ``max_payload`` bytes.
        """
        _check_name("service", service)
        self._service = service
        self._instance = secrets.token_hex(16)
        self._address = address
        self._queue_capacity = queue_capacity
        self._max_payload = max_payload
        # Not changed after start().
        self._handlers: dict[str, Handler] = {}
        self._ids = itertools.count(1)
        self._context = zmq.Context()

        # Guards the state, the commands, the ids and the wake-up socket.
        self._lock = threading.Lock()
        self._state = _State.CREATED
        self._commands: deque[Callable[[], None]] = deque()
        self._endpoint = ""

        # Used only by the I/O thread once it runs.
        self._services: dict[str, _Service] = {}
        self._pending: dict[int, _Pending] = {}
        self._stopping = False

    @property
    def endpoint(self) -> str:
        """The address actually bound. Empty before ``start``."""
        return self._endpoint

    @property
    def instance(self) -> str:
        """Identifies this node. Different every time a process starts."""
        return self._instance

    def serve(self, operation: str, handler: Handler) -> None:
        """Sets the handler for an operation. Must be called before ``start``.

        An exception from the handler is reported to the caller as
        ``ErrorCode.HANDLER_FAILED``, with the exception's text. So is a reply
        that cannot be sent, such as one with too large a payload.
        """
        _check_name("operation", operation)
        with self._lock:
            if self._state is not _State.CREATED:
                raise RuntimeError("handlers must be set before the node starts")
            self._handlers[operation] = handler

    def add_peer(self, service: str, address: str) -> None:
        """Adds an instance of ``service`` that listens on ``address``.

        Raises ``zmq.ZMQError`` if the address is not valid. Discovery will
        replace this in milestone M5.
        """
        _check_name("service", service)
        with self._lock:
            if self._state is _State.STOPPED:
                raise RuntimeError("the node has stopped")
            # Connecting a throwaway socket reports a bad address to the caller.
            with self._context.socket(zmq.DEALER) as probe:
                probe.linger = 0
                probe.connect(address)
        if not self._post(partial(self._add_peer, service, address)):
            raise RuntimeError("the node has stopped")

    def start(self) -> None:
        """Binds the address and starts the threads. Possible only once."""
        with self._lock:
            if self._state is not _State.CREATED:
                raise RuntimeError("a node can be started once")

            router = self._context.socket(zmq.ROUTER)
            try:
                router.linger = _LINGER_MS
                router.bind(self._address)
            except BaseException:
                router.close()
                raise
            self._router = router
            self._wake_receiver = self._context.socket(zmq.PAIR)
            self._wake_receiver.linger = 0
            self._wake_receiver.bind(_WAKE_ADDRESS)
            self._wake_sender = self._context.socket(zmq.PAIR)
            self._wake_sender.linger = 0
            self._wake_sender.connect(_WAKE_ADDRESS)
            self._endpoint = router.last_endpoint.decode()

            self._callbacks = CallbackQueue(self._queue_capacity)
            # The new thread takes over the router, the wake-up receiver and
            # the peers.
            self._io_thread = threading.Thread(
                target=self._run, name="peerbus-io", daemon=True
            )
            self._io_thread.start()
            self._state = _State.RUNNING

    def stop(self) -> None:
        """Stops the node. Does nothing if it is not running.

        Waiting calls fail, and requests that a handler has not started are
        discarded. Must not be called from a handler or a future's callback.
        """
        with self._lock:
            if self._state is not _State.RUNNING:
                return
        if (
            self._callbacks.on_callback_thread()
            or threading.current_thread() is self._io_thread
        ):
            raise RuntimeError("a node cannot be stopped from its own threads")

        # Handlers first, so that the last reply can still be sent.
        self._callbacks.stop()
        with self._lock:
            self._state = _State.STOPPED
            self._commands.append(self._request_stop)
            self._wake()
        self._io_thread.join()
        self._wake_sender.close()
        self._context.term()

    def request_async(
        self,
        service: str,
        operation: str,
        payload: bytes = b"",
        *,
        content_type: str = "application/octet-stream",
        timeout: float,
    ) -> "Future[Reply]":
        """Sends a request to one instance of ``service``, rotating between them.

        If none is connected, waits for one until ``timeout`` seconds have
        passed. The future raises ``UnavailableError``,
        ``RequestTimeoutError`` or ``RemoteError``. The request is never
        retried, and the future cannot be cancelled. Requires a started node.

        Callbacks added to the future run on the networking thread, so they
        must not block.

        Raises ``ValueError`` for a payload larger than the node's
        ``max_payload``.
        """
        _check_name("service", service)
        _check_name("operation", operation)
        if math.isnan(timeout):
            raise ValueError("timeout must be a number")
        data = self._sendable(payload)
        with self._lock:
            if self._state is _State.CREATED:
                raise RuntimeError("the node has not been started")
            request_id = next(self._ids)

        # Built here, so that wrong types are reported to the caller.
        request = envelope_pb2.Envelope(
            protocol_version=PROTOCOL_VERSION,
            kind=envelope_pb2.KIND_REQUEST,
            id=request_id,
            source_service=self._service,
            source_instance=self._instance,
            subject=operation,
            content_type=content_type,
        )
        future: Future[Reply] = Future()
        future.set_running_or_notify_cancel()
        pending = _Pending(
            service=service,
            request=request,
            payload=data,
            deadline=time.monotonic() + min(timeout, _MAX_TIMEOUT_MS / 1000),
            future=future,
        )
        if not self._post(partial(self._add_pending, pending)):
            future.set_exception(UnavailableError("the node has stopped"))
        return future

    def request(
        self,
        service: str,
        operation: str,
        payload: bytes = b"",
        *,
        content_type: str = "application/octet-stream",
        timeout: float,
    ) -> Reply:
        """Like ``request_async``, but waits for the result.

        In a handler it delays all other handlers, and a request to this same
        node cannot be answered.
        """
        if threading.current_thread() is getattr(self, "_io_thread", None):
            raise RuntimeError("a future's callback must not wait for a request")
        return self.request_async(
            service,
            operation,
            payload,
            content_type=content_type,
            timeout=timeout,
        ).result()

    def __enter__(self) -> "Node":
        return self

    def __exit__(self, *exc_info: object) -> None:
        self.stop()

    def _sendable(self, payload: bytes) -> bytes:
        """Returns a copy of the payload, if it may be sent."""
        data = bytes(memoryview(payload))
        if len(data) > self._max_payload:
            raise ValueError(
                f"the payload of {len(data)} bytes exceeds the limit of "
                f"{self._max_payload}"
            )
        return data

    def _post(self, command: Callable[[], None]) -> bool:
        """Runs ``command`` on the I/O thread.

        Commands posted before ``start`` run when the node starts. Returns False
        once the node has stopped.
        """
        with self._lock:
            if self._state is _State.STOPPED:
                return False
            self._commands.append(command)
            if self._state is _State.RUNNING:
                self._wake()
        return True

    def _wake(self) -> None:
        """Requires the lock."""
        try:
            self._wake_sender.send(b"", flags=zmq.DONTWAIT)
        except zmq.Again:
            pass  # Wake-ups are already waiting.

    # Everything from here to _run_handler() runs on the I/O thread.

    def _run(self) -> None:
        while True:
            self._run_commands()
            if self._stopping:
                break
            self._receive_requests()
            self._receive_replies()
            self._send_pending()
            self._expire_pending()
            self._wait()
        self._fail_pending()
        for service in self._services.values():
            for socket in service.peers.values():
                if socket is not None:
                    socket.close()
        self._router.close()
        self._wake_receiver.close()

    def _run_commands(self) -> None:
        while _receive(self._wake_receiver) is not None:
            pass
        with self._lock:
            commands, self._commands = self._commands, deque()
        for command in commands:
            command()

    def _request_stop(self) -> None:
        self._stopping = True

    def _add_peer(self, service: str, address: str) -> None:
        self._services.setdefault(service, _Service()).peers.setdefault(address)

    def _add_pending(self, pending: _Pending) -> None:
        self._pending[pending.request.id] = pending

    def _receive_requests(self) -> None:
        for _ in range(_BATCH):
            frames = _receive(self._router)
            if frames is None:
                return
            self._handle_request(frames)

    def _handle_request(self, frames: list[bytes]) -> None:
        # The ROUTER socket puts the sender's identity before the two frames.
        try:
            if len(frames) != 3:
                raise ValueError("wrong number of frames")
            identity, envelope, payload = frames
            request = _parse_envelope(envelope, envelope_pb2.KIND_REQUEST)
        except ValueError as problem:
            _LOG.warning("dropped an incoming message: %s", problem)
            return

        handler = self._handlers.get(request.subject)
        if handler is None:
            self._send_error(
                identity,
                request,
                ErrorCode.NOT_FOUND,
                f"unknown operation: {request.subject}",
            )
            return

        message = Message(payload, request.content_type)
        job = partial(self._run_handler, identity, request, handler, message)
        if not self._callbacks.try_post(job):
            self._send_error(
                identity,
                request,
                ErrorCode.BUSY,
                "the receiver's queue is full",
            )

    def _reply_to(
        self, request: envelope_pb2.Envelope
    ) -> envelope_pb2.Envelope:
        return envelope_pb2.Envelope(
            protocol_version=PROTOCOL_VERSION,
            kind=envelope_pb2.KIND_REPLY,
            id=request.id,
            source_service=self._service,
            source_instance=self._instance,
            subject=request.subject,
        )

    def _send_error(
        self,
        identity: bytes,
        request: envelope_pb2.Envelope,
        code: ErrorCode,
        text: str,
    ) -> None:
        reply = self._reply_to(request)
        reply.error.code = code
        reply.error.message = text
        self._send_reply(identity, reply.SerializeToString(), b"")

    def _send_reply(
        self, identity: bytes, envelope: bytes, payload: bytes
    ) -> None:
        # A ROUTER socket drops what it cannot deliver, so this never blocks.
        self._router.send_multipart([identity, envelope, payload])

    def _receive_replies(self) -> None:
        for service in self._services.values():
            for address, socket in service.peers.items():
                if socket is None:
                    continue
                for _ in range(_BATCH):
                    frames = _receive(socket)
                    if frames is None:
                        break
                    self._handle_reply(frames, address)

    def _handle_reply(self, frames: list[bytes], address: str) -> None:
        try:
            if len(frames) != 2:
                raise ValueError("wrong number of frames")
            reply = _parse_envelope(frames[0], envelope_pb2.KIND_REPLY)
        except ValueError as problem:
            _LOG.warning("dropped a message from %s: %s", address, problem)
            return
        # Replies that arrive after their request has failed are dropped.
        pending = self._pending.get(reply.id)
        if pending is None or not pending.sent:
            return

        del self._pending[reply.id]
        if reply.HasField("error"):
            pending.future.set_exception(
                RemoteError(reply.error.code, reply.error.message)
            )
        else:
            pending.future.set_result(
                Reply(
                    payload=frames[1],
                    content_type=reply.content_type,
                    source_service=reply.source_service,
                    source_instance=reply.source_instance,
                )
            )

    def _send_pending(self) -> None:
        """Sends waiting requests in the order they were made."""
        now = time.monotonic()
        for pending in self._pending.values():
            if pending.sent or pending.deadline <= now:
                continue
            service = self._services.get(pending.service)
            if service is not None:
                pending.sent = self._try_send(service, pending, now)

    def _try_send(
        self, service: _Service, pending: _Pending, now: float
    ) -> bool:
        """Sends to the next peer that can take the message."""
        for address, socket in list(service.peers.items()):
            if socket is None:
                service.peers[address] = self._connect(address)

        remaining_ms = math.ceil((pending.deadline - now) * 1000)
        pending.request.timeout_ms = min(max(remaining_ms, 1), _MAX_TIMEOUT_MS)
        frames = [pending.request.SerializeToString(), pending.payload]

        sockets = list(service.peers.values())
        for offset in range(len(sockets)):
            index = (service.next + offset) % len(sockets)
            try:
                sockets[index].send_multipart(frames, flags=zmq.DONTWAIT)
            except zmq.Again:
                continue
            service.next = (index + 1) % len(sockets)
            return True
        return False

    def _connect(self, address: str) -> zmq.Socket:
        socket = self._context.socket(zmq.DEALER)
        socket.linger = 0
        # Queue nothing until connected, so that a request that fails with
        # UnavailableError is never delivered later.
        socket.immediate = 1
        socket.connect(address)
        return socket

    def _expire_pending(self) -> None:
        now = time.monotonic()
        expired = [
            request_id
            for request_id, pending in self._pending.items()
            if pending.deadline <= now
        ]
        for request_id in expired:
            pending = self._pending.pop(request_id)
            if pending.sent:
                error = RequestTimeoutError("no reply in time")
            else:
                error = UnavailableError(
                    f"no instance of '{pending.service}' could take the "
                    "request in time"
                )
            pending.future.set_exception(error)

    def _fail_pending(self) -> None:
        pending_requests, self._pending = self._pending, {}
        for pending in pending_requests.values():
            if pending.sent:
                error = RequestTimeoutError(
                    "the node stopped before a reply arrived"
                )
            else:
                error = UnavailableError(
                    "the node stopped before the request was sent"
                )
            pending.future.set_exception(error)

    def _wait(self) -> None:
        """Sleeps until a socket needs attention or a request expires."""
        waiting_to_send = {
            pending.service
            for pending in self._pending.values()
            if not pending.sent
        }
        poller = zmq.Poller()
        poller.register(self._wake_receiver, zmq.POLLIN)
        poller.register(self._router, zmq.POLLIN)
        for name, service in self._services.items():
            events = zmq.POLLIN
            if name in waiting_to_send:
                events |= zmq.POLLOUT
            for socket in service.peers.values():
                if socket is not None:
                    poller.register(socket, events)

        timeout_ms = None  # No limit.
        if self._pending:
            deadline = min(p.deadline for p in self._pending.values())
            remaining_ms = math.ceil((deadline - time.monotonic()) * 1000)
            timeout_ms = min(max(remaining_ms, 0), _MAX_WAIT_MS)
        poller.poll(timeout_ms)

    # Runs on the callback thread.

    def _run_handler(
        self,
        identity: bytes,
        request: envelope_pb2.Envelope,
        handler: Handler,
        message: Message,
    ) -> None:
        reply = self._reply_to(request)
        try:
            result = handler(message)
            # Raises here, not on the I/O thread, if the types are wrong.
            payload = self._sendable(result.payload)
            reply.content_type = result.content_type
        except BaseException as error:
            # Nothing may end the callback thread.
            _LOG.exception("the handler for '%s' failed", request.subject)
            payload = b""
            reply.error.code = ErrorCode.HANDLER_FAILED
            reply.error.message = _describe(error)
        self._post(
            partial(
                self._send_reply, identity, reply.SerializeToString(), payload
            )
        )


def _receive(socket: zmq.Socket) -> list[bytes] | None:
    """Returns the frames of one waiting message, or None."""
    try:
        return socket.recv_multipart(flags=zmq.DONTWAIT)
    except zmq.Again:
        return None


def _parse_envelope(frame: bytes, kind: int) -> envelope_pb2.Envelope:
    """Parses an envelope of the expected kind and a known version.

    Raises ``ValueError`` if the frame is anything else.
    """
    try:
        envelope = envelope_pb2.Envelope.FromString(frame)
    except DecodeError:
        raise ValueError("the envelope does not parse") from None
    if envelope.protocol_version != PROTOCOL_VERSION:
        raise ValueError("unknown protocol version")
    if envelope.kind != kind:
        raise ValueError("unexpected message kind")
    return envelope


def _check_name(what: str, name: str) -> None:
    if not _NAME.fullmatch(name):
        raise ValueError(f"invalid {what} name: {name!r}")


def _describe(error: BaseException) -> str:
    """The text of an exception, made safe to put in an envelope."""
    try:
        text = str(error)
    except Exception:
        text = type(error).__name__
    # Replaces characters that cannot be encoded, such as lone surrogates.
    return text.encode("utf-8", "replace").decode("utf-8")
