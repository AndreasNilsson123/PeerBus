"""What requests and replies carry."""

from dataclasses import dataclass


@dataclass(frozen=True)
class Message:
    """A payload and the type that describes it."""

    payload: bytes = b""
    content_type: str = "application/octet-stream"


@dataclass(frozen=True)
class Reply:
    """The answer to a request."""

    payload: bytes
    content_type: str
    source_service: str
    source_instance: str
