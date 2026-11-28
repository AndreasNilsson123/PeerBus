"""Errors raised to callers, see docs/architecture.md."""


class PeerBusError(Exception):
    """Base class of all PeerBus errors."""


class UnavailableError(PeerBusError):
    """No connection was made in time, so the request was not sent."""


class RequestTimeoutError(PeerBusError, TimeoutError):
    """No reply arrived in time. The request may have been processed."""


class RemoteError(PeerBusError):
    """The receiver reported an error.

    ``code`` is a ``peerbus.v1.ErrorCode`` value.
    """

    def __init__(self, code: int, message: str) -> None:
        super().__init__(message)
        self.code = code
