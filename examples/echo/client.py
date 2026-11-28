"""Sends a message to the echo server and prints the reply."""

import argparse
import sys

from peerbus import PeerBusError, RequestClient


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("message", nargs="?", default="hello")
    parser.add_argument("--address", default="tcp://127.0.0.1:5555")
    arguments = parser.parse_args()

    with RequestClient(arguments.address, "echo-client") as client:
        try:
            reply = client.request(
                "echo",
                arguments.message.encode(),
                content_type="text/plain",
                timeout=2,
            )
        except PeerBusError as error:
            print(f"{type(error).__name__}: {error}", file=sys.stderr)
            return 1

    print(f"{reply.source_service} replied: {reply.payload.decode()}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
