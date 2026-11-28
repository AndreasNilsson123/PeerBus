"""Writes a .bin file for every .textproto file in vectors/.

The .bin files fix the wire format. Run this only to add a vector or after an
intended protocol change, never just to make a failing test pass.
"""

from pathlib import Path

from google.protobuf import text_format

from peerbus.v1 import envelope_pb2

VECTOR_DIR = Path(__file__).resolve().parent / "vectors"


def main() -> None:
    for source in sorted(VECTOR_DIR.glob("*.textproto")):
        envelope = text_format.Parse(
            source.read_text(encoding="utf-8"), envelope_pb2.Envelope()
        )
        data = envelope.SerializeToString(deterministic=True)
        source.with_suffix(".bin").write_bytes(data)
        print(f"{source.stem}: {len(data)} bytes")


if __name__ == "__main__":
    main()
