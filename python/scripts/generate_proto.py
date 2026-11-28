"""Generates the Python Protobuf code from the shared .proto files."""

import sys
from pathlib import Path

from grpc_tools import protoc

REPOSITORY = Path(__file__).resolve().parents[2]
PROTO_DIR = REPOSITORY / "proto"
OUTPUT_DIR = REPOSITORY / "python" / "src"


def main() -> int:
    sources = sorted(PROTO_DIR.glob("peerbus/v1/*.proto"))
    return protoc.main(
        [
            "protoc",
            f"--proto_path={PROTO_DIR}",
            f"--python_out={OUTPUT_DIR}",
            f"--pyi_out={OUTPUT_DIR}",
            *map(str, sources),
        ]
    )


if __name__ == "__main__":
    sys.exit(main())
