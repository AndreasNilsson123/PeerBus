# Wire protocol

Version: **1, draft**. It may change without notice until the first release.

The message definitions are in [`proto/peerbus/v1`](../proto/peerbus/v1). This
document describes how they travel.

## Framing

Messages are ZeroMQ multipart messages. The payload is a separate frame, so the
library never has to parse or copy it into the envelope.

| Pattern | Frames |
|---|---|
| Event | topic, envelope, payload |
| Request, reply | envelope, payload |
| Work | envelope, payload |

ROUTER sockets add and remove their own identity frame, which is not part of
this protocol.

- **topic** is the UTF-8 topic followed by a `.` character. The topic
  `prices.eur` is sent as `prices.eur.`. A subscriber subscribes to
  `prices.` to receive it, which does not match `pricesheet.`. To receive
  everything, it subscribes to the empty prefix.
- **envelope** is a serialized `peerbus.v1.Envelope`.
- **payload** is opaque bytes, described by `content_type`. It may be empty.

## Envelope rules

| Field | Event | Request | Reply | Work |
|---|---|---|---|---|
| `protocol_version` | 1 | 1 | 1 | 1 |
| `kind` | `EVENT` | `REQUEST` | `REPLY` | `WORK` |
| `id` | Unique per sender | Unique per sender | Copied from the request | Unique per sender |
| `source_service`, `source_instance` | Set | Set | Set | Set |
| `subject` | Topic | Operation | Operation | Operation |
| `timeout_ms` | 0 | Time left | 0 | 0 |
| `error` | Absent | Absent | Set on failure | Absent |

`id` is a counter starting at 1. It is unique only together with
`source_instance`.

`timeout_ms` is a duration, not a timestamp, so hosts need no synchronized
clocks.

A receiver drops, and logs, a message with the wrong number of frames, an
envelope that does not parse, or an unknown `protocol_version`.

The default largest payload is 1 MiB. Senders reject larger ones. A node
answers with `HANDLER_FAILED` if a handler's reply is too large.

## Names

Service, operation, topic and mesh names are one or more segments separated by
`.`. A segment is one or more of the characters `a-z`, `0-9` and `-`. Libraries
reject other names before sending.

## Discovery

A beacon is one UDP datagram holding the four bytes `PBUS` followed by a
serialized `peerbus.v1.Announce`.

| Setting | Default |
|---|---|
| Multicast group | `239.255.77.77` |
| UDP port | `47700` |
| TTL | 1 |
| Interval | 1 s |
| Expiry | 5 s |

A port of 0 in `Announce` means the node does not offer that socket.

### Static peers

A node connects a DEALER socket to the configured ROUTER address and sends a
`HELLO` envelope whose payload is its own `Announce`. The peer answers with a
`HELLO` carrying its `Announce`. Both repeat this at the beacon interval.

Because the receiver of a `HELLO` has no packet source address to rely on, the
sender fills in `Announce.host` in this mode.
