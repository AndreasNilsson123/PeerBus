"""Errors raised to callers, see docs/architecture.md."""

from enum import IntEnum


class PeerBusError(Exception):
    """Base class of all PeerBus errors."""


class UnavailableError(PeerBusError):
    """No suitable peer could take the request in time, so it was not sent."""


class RequestTimeoutError(PeerBusError, TimeoutError):
    """The request was sent but no reply arrived. It may have been processed."""


class ErrorCode(IntEnum):
    """The values of ``peerbus.v1.ErrorCode``."""

    NOT_FOUND = 1
    HANDLER_FAILED = 2
    BUSY = 3


class RemoteError(PeerBusError):
    """The receiver reported an error.

    ``code`` is usually an ``ErrorCode`` value. A newer peer may send others.
    """

    def __init__(self, code: int, message: str) -> None:
        super().__init__(message)
        self.code = code
