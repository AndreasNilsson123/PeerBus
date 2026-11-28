"""Checks that code generation and the dependencies work together."""

import zmq

from peerbus import PROTOCOL_VERSION
from peerbus.v1 import envelope_pb2


def test_envelope_crosses_a_zeromq_socket():
    sent = envelope_pb2.Envelope(
        protocol_version=PROTOCOL_VERSION,
        kind=envelope_pb2.KIND_REQUEST,
        subject="quote.get",
    )

    with zmq.Context() as context:
        with context.socket(zmq.PAIR) as receiver, context.socket(zmq.PAIR) as sender:
            receiver.rcvtimeo = 5_000
            receiver.bind("inproc://smoke")
            sender.connect("inproc://smoke")

            sender.send(sent.SerializeToString())
            received = envelope_pb2.Envelope.FromString(receiver.recv())

    assert received == sent
