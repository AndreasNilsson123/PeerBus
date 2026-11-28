"""Checks the shared test vectors in interop/vectors."""

from pathlib import Path

import pytest
from google.protobuf import text_format

from peerbus.v1 import envelope_pb2

VECTOR_DIR = Path(__file__).resolve().parents[2] / "interop" / "vectors"


@pytest.mark.parametrize(
    "name", ["event", "request", "reply", "reply-error", "work"]
)
def test_reads_and_reproduces_the_envelope(name):
    text = (VECTOR_DIR / f"{name}.textproto").read_text(encoding="utf-8")
    expected = text_format.Parse(text, envelope_pb2.Envelope())

    decoded = envelope_pb2.Envelope.FromString(
        (VECTOR_DIR / f"{name}.bin").read_bytes()
    )
    assert decoded == expected

    reproduced = envelope_pb2.Envelope.FromString(expected.SerializeToString())
    assert reproduced == decoded


def test_every_vector_is_listed():
    names = {path.stem for path in VECTOR_DIR.glob("*.textproto")}
    assert names == {"event", "request", "reply", "reply-error", "work"}
    assert names == {path.stem for path in VECTOR_DIR.glob("*.bin")}
