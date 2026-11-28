import contextlib
import logging
import subprocess
import sys
import threading
import time

import pytest
import zmq

from peerbus import (
    DEFAULT_MAX_PAYLOAD,
    PROTOCOL_VERSION,
    ErrorCode,
    Message,
    Node,
    RemoteError,
    RequestTimeoutError,
    UnavailableError,
)
from peerbus.v1 import envelope_pb2

# Long enough for a slow build machine. Tests that succeed never wait this long.
PATIENCE = 10


@pytest.fixture
def make_node():
    """Creates nodes and stops them after the test."""
    nodes = []
    gate = threading.Event()

    def make(service, **options):
        node = Node(service, **options)
        nodes.append(node)
        return node

    # Handlers that block wait on this, so that a failing test does not hang.
    make.gate = gate
    yield make
    gate.set()
    for node in reversed(nodes):
        node.stop()


def echo(request):
    return request


def blocking(make_node, started=None):
    """A handler that echoes once the gate opens."""

    def handler(request):
        if started is not None:
            started.set()
        make_node.gate.wait(PATIENCE)
        return request

    return handler


def connected(make_node, handlers, **options):
    """Returns a started server and a started client that knows it."""
    server = make_node("server", **options)
    for operation, handler in handlers.items():
        server.serve(operation, handler)
    server.start()
    client = make_node("client")
    client.add_peer("server", server.endpoint)
    client.start()
    return server, client


def call(client, operation, payload=b"", **options):
    options.setdefault("timeout", PATIENCE)
    return client.request("server", operation, payload, **options)


def logged(caplog, level):
    """The library's log messages of one level."""
    return [
        record.getMessage()
        for record in caplog.records
        if record.name == "peerbus" and record.levelno == level
    ]


def unused_address():
    with zmq.Context() as context, context.socket(zmq.ROUTER) as socket:
        port = socket.bind_to_random_port("tcp://127.0.0.1")
    return f"tcp://127.0.0.1:{port}"


def test_replies_to_a_request(make_node):
    server, client = connected(make_node, {"echo": echo})

    reply = call(client, "echo", b"hello", content_type="text/plain")

    assert reply.payload == b"hello"
    assert reply.content_type == "text/plain"
    assert reply.source_service == "server"
    assert reply.source_instance == server.instance
    assert len(server.instance) == 32
    assert server.instance != client.instance


def test_matches_concurrent_requests_to_their_replies(make_node):
    _, client = connected(make_node, {"echo": echo})

    futures = [
        client.request_async(
            "server", "echo", str(number).encode(), timeout=PATIENCE
        )
        for number in range(200)
    ]

    for number, future in enumerate(futures):
        assert future.result(PATIENCE).payload == str(number).encode()


def test_reports_an_unknown_operation(make_node):
    _, client = connected(make_node, {"echo": echo})

    with pytest.raises(RemoteError) as raised:
        call(client, "missing")

    assert raised.value.code == ErrorCode.NOT_FOUND


def fail(request):
    raise ValueError("handler broke")


class Unprintable(Exception):
    def __str__(self):
        raise ValueError("no text")


def fail_without_text(request):
    raise Unprintable


@pytest.mark.parametrize(
    "handler",
    [
        fail,
        lambda request: None,
        lambda request: Message("not bytes"),
        lambda request: Message(b"", content_type=7),
        lambda request: sys.exit(1),
        lambda request: Message(b"x" * (DEFAULT_MAX_PAYLOAD + 1)),
        fail_without_text,
    ],
    ids=[
        "raises",
        "no-message",
        "text-payload",
        "bad-type",
        "exits",
        "too-large",
        "unprintable",
    ],
)
def test_reports_a_handler_failure_and_keeps_working(make_node, handler):
    _, client = connected(make_node, {"fail": handler, "echo": echo})

    with pytest.raises(RemoteError) as raised:
        call(client, "fail")

    assert raised.value.code == ErrorCode.HANDLER_FAILED
    assert call(client, "echo", b"alive").payload == b"alive"


def test_sends_the_text_of_a_handler_failure(make_node):
    def broken(request):
        raise ValueError("bad \udcff text")

    _, client = connected(make_node, {"fail": broken})

    with pytest.raises(RemoteError, match="bad \\? text"):
        call(client, "fail")


def test_logs_a_handler_failure_with_its_traceback(make_node, caplog):
    _, client = connected(make_node, {"fail": fail})

    with pytest.raises(RemoteError):
        call(client, "fail")

    assert logged(caplog, logging.ERROR) == ["the handler for 'fail' failed"]
    [record] = [r for r in caplog.records if r.name == "peerbus"]
    assert isinstance(record.exc_info[1], ValueError)


def test_drops_and_logs_invalid_requests(make_node, caplog):
    server = make_node("server")
    server.serve("echo", echo)
    server.start()
    request = {
        "protocol_version": PROTOCOL_VERSION,
        "kind": envelope_pb2.KIND_REQUEST,
        "id": 1,
        "subject": "echo",
    }

    def envelope(**changes):
        fields = {**request, **changes}
        return envelope_pb2.Envelope(**fields).SerializeToString()

    with zmq.Context() as context, context.socket(zmq.DEALER) as socket:
        socket.linger = 0
        socket.connect(server.endpoint)
        socket.send(b"lonely")
        socket.send_multipart([b"\xff\xff\xff", b""])
        newer = envelope(protocol_version=PROTOCOL_VERSION + 1)
        socket.send_multipart([newer, b""])
        socket.send_multipart([envelope(kind=envelope_pb2.KIND_EVENT), b""])
        socket.send_multipart([envelope(), b"valid"])

        # One connection keeps its order, so the first answer is to the valid
        # request.
        assert socket.poll(PATIENCE * 1000), "no reply"
        assert socket.recv_multipart()[1] == b"valid"

    assert logged(caplog, logging.WARNING) == [
        f"dropped an incoming message: {problem}"
        for problem in (
            "wrong number of frames",
            "the envelope does not parse",
            "unknown protocol version",
            "unexpected message kind",
        )
    ]


def test_reports_a_handler_that_tries_to_stop_its_node(make_node):
    server = make_node("server")
    server.serve("stop", lambda request: server.stop())
    server.start()
    client = make_node("client")
    client.add_peer("server", server.endpoint)
    client.start()

    with pytest.raises(RemoteError, match="cannot be stopped"):
        call(client, "stop")


def test_is_busy_when_its_queue_is_full(make_node):
    started = threading.Event()
    _, client = connected(
        make_node,
        {"wait": blocking(make_node, started)},
        queue_capacity=1,
    )

    def send():
        return client.request_async("server", "wait", timeout=PATIENCE)

    running = send()
    assert started.wait(PATIENCE)
    waiting = send()
    refused = send()

    with pytest.raises(RemoteError) as raised:
        refused.result(PATIENCE)
    assert raised.value.code == ErrorCode.BUSY
    make_node.gate.set()
    running.result(PATIENCE)
    waiting.result(PATIENCE)


def test_times_out_when_the_reply_is_late(make_node):
    _, client = connected(
        make_node, {"echo": echo, "wait": blocking(make_node)}
    )
    # Connect first, so that the short timeout below covers only the reply.
    call(client, "echo")

    with pytest.raises(RequestTimeoutError):
        call(client, "wait", timeout=0.2)

    make_node.gate.set()
    # The late reply is dropped and later requests still work.
    assert call(client, "echo", b"again").payload == b"again"


def test_fails_a_sent_request_with_a_timeout_when_stopped(make_node):
    started = threading.Event()
    _, client = connected(make_node, {"wait": blocking(make_node, started)})
    future = client.request_async("server", "wait", timeout=PATIENCE)
    assert started.wait(PATIENCE)

    client.stop()

    with pytest.raises(RequestTimeoutError):
        future.result(PATIENCE)


def test_fails_an_unsent_request_as_unavailable_when_stopped(make_node):
    client = make_node("client")
    client.start()
    future = client.request_async("server", "echo", timeout=PATIENCE)

    client.stop()

    with pytest.raises(UnavailableError):
        future.result(PATIENCE)


def test_is_unavailable_without_a_peer(make_node):
    client = make_node("client")
    client.start()

    with pytest.raises(UnavailableError):
        call(client, "echo", timeout=0.1)


def test_is_unavailable_when_nothing_listens(make_node):
    client = make_node("client")
    client.add_peer("server", unused_address())
    client.start()

    with pytest.raises(UnavailableError):
        call(client, "echo", timeout=0.2)


def test_sends_a_waiting_request_to_a_peer_added_later(make_node):
    server = make_node("server")
    server.serve("echo", echo)
    server.start()
    client = make_node("client")
    client.start()

    future = client.request_async(
        "server", "echo", b"early", timeout=PATIENCE
    )
    client.add_peer("server", server.endpoint)

    assert future.result(PATIENCE).payload == b"early"


def test_accepts_an_unlimited_timeout(make_node):
    _, client = connected(make_node, {"echo": echo})

    future = client.request_async(
        "server", "echo", b"patient", timeout=float("inf")
    )

    assert future.result(PATIENCE).payload == b"patient"


def test_rotates_between_instances(make_node):
    client = make_node("client")
    instances = set()
    for _ in range(2):
        server = make_node("server")
        server.serve("echo", echo)
        server.start()
        client.add_peer("server", server.endpoint)
        instances.add(server.instance)
    client.start()

    # The instances may connect at different times.
    seen = set()
    deadline = time.monotonic() + PATIENCE
    while len(seen) < 2 and time.monotonic() < deadline:
        seen.add(call(client, "echo").source_instance)

    assert seen == instances


def test_lets_a_handler_send_a_request(make_node):
    backend = make_node("backend")
    backend.serve("echo", echo)
    backend.start()
    front = make_node("server")
    front.add_peer("backend", backend.endpoint)

    def forward(request):
        reply = front.request(
            "backend", "echo", request.payload, timeout=PATIENCE
        )
        return Message(reply.payload)

    front.serve("forward", forward)
    front.start()
    client = make_node("client")
    client.add_peer("server", front.endpoint)
    client.start()

    assert call(client, "forward", b"through").payload == b"through"


def test_refuses_to_wait_in_a_future_callback(make_node):
    started = threading.Event()
    _, client = connected(
        make_node, {"echo": echo, "wait": blocking(make_node, started)}
    )
    future = client.request_async("server", "wait", timeout=PATIENCE)
    # Not done yet, so the callback will run on the networking thread.
    assert started.wait(PATIENCE)
    outcome = []
    done = threading.Event()

    def callback(_):
        try:
            call(client, "echo")
        except RuntimeError as error:
            outcome.append(error)
        done.set()

    future.add_done_callback(callback)
    make_node.gate.set()

    assert done.wait(PATIENCE)
    assert len(outcome) == 1


def test_rejects_misuse(make_node):
    node = make_node("node")
    assert node.endpoint == ""
    with pytest.raises(RuntimeError):
        node.request("server", "echo", timeout=0.1)
    with pytest.raises(zmq.ZMQError):
        node.add_peer("server", "not an address")

    node.start()
    with pytest.raises(RuntimeError):
        node.start()
    with pytest.raises(RuntimeError):
        node.serve("echo", echo)
    with pytest.raises(TypeError):
        node.request("server", "echo", "not bytes", timeout=0.1)
    with pytest.raises(ValueError):
        node.request("server", "echo", timeout=float("nan"))

    node.stop()
    node.stop()
    with pytest.raises(RuntimeError):
        node.start()
    with pytest.raises(RuntimeError):
        node.add_peer("server", "tcp://127.0.0.1:5555")
    with pytest.raises(UnavailableError):
        node.request("server", "echo", timeout=0.1)


@pytest.mark.parametrize(
    "name",
    [
        "",
        ".",
        ".a",
        "a.",
        "a..b",
        "Upper",
        "under_score",
        "with space",
        "name\n",
        "café",
    ],
)
def test_rejects_an_invalid_name(make_node, name):
    with pytest.raises(ValueError, match="invalid service name"):
        make_node(name)
    node = make_node("node")
    with pytest.raises(ValueError, match="invalid operation name"):
        node.serve(name, echo)
    with pytest.raises(ValueError, match="invalid service name"):
        node.add_peer(name, "tcp://127.0.0.1:5555")
    node.start()
    with pytest.raises(ValueError, match="invalid service name"):
        node.request(name, "echo", timeout=0.1)
    with pytest.raises(ValueError, match="invalid operation name"):
        node.request("server", name, timeout=0.1)


def test_accepts_dotted_names(make_node):
    server = make_node("good-1.name.2")
    server.serve("quote.get", echo)
    server.start()
    client = make_node("client")
    client.add_peer("good-1.name.2", server.endpoint)
    client.start()

    client.request("good-1.name.2", "quote.get", timeout=PATIENCE)


def test_sends_payloads_up_to_the_default_limit(make_node):
    _, client = connected(make_node, {"echo": echo})
    largest = b"x" * DEFAULT_MAX_PAYLOAD

    assert call(client, "echo", largest).payload == largest
    with pytest.raises(ValueError, match="exceeds the limit"):
        call(client, "echo", largest + b"x")


def test_uses_the_configured_payload_limit(make_node):
    server = make_node("server")
    server.serve("echo", echo)
    server.start()
    client = make_node("client", max_payload=4)
    client.add_peer("server", server.endpoint)
    client.start()

    assert call(client, "echo", b"1234").payload == b"1234"
    with pytest.raises(ValueError, match="exceeds the limit"):
        call(client, "echo", b"12345")


def test_rejects_a_content_type_that_cannot_be_encoded(make_node):
    _, client = connected(make_node, {"echo": echo})

    with pytest.raises(ValueError):
        call(client, "echo", content_type="\udcff")


def test_can_retry_start_after_a_failed_bind(make_node):
    first = make_node("first")
    first.start()
    second = make_node("second", address=first.endpoint)
    with pytest.raises(zmq.ZMQError):
        second.start()
    first.stop()

    # The port may take a moment to become free.
    deadline = time.monotonic() + PATIENCE
    while True:
        with contextlib.suppress(zmq.ZMQError):
            second.start()
            break
        assert time.monotonic() < deadline
        time.sleep(0.01)


def test_a_program_can_exit_without_stopping_its_node():
    program = (
        "from peerbus import Node\n"
        "node = Node('forgetful')\n"
        "node.start()\n"
        "print('done')\n"
    )

    result = subprocess.run(
        [sys.executable, "-c", program],
        capture_output=True,
        text=True,
        timeout=PATIENCE * 2,
    )

    assert result.returncode == 0, result.stderr
    assert result.stdout.strip() == "done"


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
        if not self._socket.poll(PATIENCE * 1000):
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
        **changes,
    }
    return [envelope_pb2.Envelope(**fields).SerializeToString(), payload]


def scripted_call(make_node, respond, payload=b"", **options):
    """Sends one request to a scripted server and returns what it received."""
    with ScriptedServer(respond) as server:
        client = make_node("tester")
        client.add_peer("server", server.address)
        client.start()
        reply = call(client, "ping", payload, **options)
    return reply, server.requests


def test_sends_the_documented_request(make_node):
    _, requests = scripted_call(
        make_node,
        lambda request: [reply_to(request)],
        b"data",
        content_type="text/plain",
        timeout=5,
    )

    [(request, payload)] = requests
    assert request.protocol_version == PROTOCOL_VERSION
    assert request.kind == envelope_pb2.KIND_REQUEST
    assert request.id == 1
    assert request.source_service == "tester"
    assert len(request.source_instance) == 32
    assert request.subject == "ping"
    assert request.content_type == "text/plain"
    assert 0 < request.timeout_ms <= 5_000
    assert payload == b"data"


def test_ignores_messages_that_are_not_the_reply(make_node, caplog):
    def respond(request):
        return [
            [b"lonely"],
            [b"\xff\xff\xff", b""],
            reply_to(request, b"old", id=request.id + 1),
            reply_to(request, b"old", protocol_version=PROTOCOL_VERSION + 1),
            reply_to(request, b"old", kind=envelope_pb2.KIND_EVENT),
            reply_to(request, b"right"),
        ]

    reply, _ = scripted_call(make_node, respond)

    assert reply.payload == b"right"
    # A reply to another request is expected after a timeout, so not logged.
    warnings = logged(caplog, logging.WARNING)
    assert [text.rsplit(": ", 1)[1] for text in warnings] == [
        "wrong number of frames",
        "the envelope does not parse",
        "unknown protocol version",
        "unexpected message kind",
    ]


def test_keeps_an_error_code_it_does_not_know(make_node):
    def respond(request):
        error = envelope_pb2.Error(code=99, message="from the future")
        return [reply_to(request, error=error)]

    with pytest.raises(RemoteError, match="from the future") as raised:
        scripted_call(make_node, respond)

    assert raised.value.code == 99
