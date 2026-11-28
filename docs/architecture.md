# Architecture

Status: **draft**. This describes the target design. So far the C++ and Python
libraries each have a node that sends and answers requests between fixed
addresses. See [ROADMAP.md](../ROADMAP.md) for the order of work.

## Scope

| Item | First version |
|---|---|
| Languages | C++17, Java 17, Python 3.10+ |
| Platforms | Windows, Linux |
| Network | One host or one LAN subnet, trusted |
| Scale | Under 50 endpoints, under 10k messages/s each, payloads under 1 MiB |
| Patterns | Publish/subscribe, request/reply, push/pull |
| Delivery | At most once |

Out of scope: persistence, authentication and encryption, guaranteed delivery,
browser clients, routing across subnets.

## Overview

Each process creates a **node**. Nodes find each other and connect directly.
There is no broker or registry.

```
        UDP multicast beacons (who is here, on which ports)
      <---------------------------------------------------->

   +------------------+                    +------------------+
   | node: orders     |  request / reply   | node: pricing    |
   | (Java service)   |------------------->| (C++ service)    |
   |                  |<-------------------|                  |
   +------------------+                    +------------------+
            ^   events                work            |
            |                           |             | events
            |      +------------------+ v             |
            +------| node: dashboard  |<--------------+
                   | (Python GUI)     |
                   +------------------+
                         ZeroMQ over TCP
```

Each language has its own native library that follows
[wire-protocol.md](wire-protocol.md). The libraries share the `.proto` files and
an interoperability test suite, not code.

| Language | ZeroMQ | Serialization |
|---|---|---|
| C++ | libzmq with cppzmq | protobuf |
| Java | JeroMQ | protobuf-java |
| Python | pyzmq | protobuf |

## Addressing

| Name | Meaning | Example |
|---|---|---|
| Mesh | Isolates independent meshes on one network | `default` |
| Service | Logical name, shared by all instances | `pricing` |
| Instance ID | Random, new on every process start | `3f9c...` (32 hex characters) |
| Operation | What a request or work item asks for | `quote.get` |
| Topic | What an event is about | `prices.eur` |

Names are dot-separated segments of `a-z`, `0-9` and `-`, such as
`quote.get`. Segments cannot be empty. The libraries reject other names.

Senders also reject payloads larger than a configurable limit, 1 MiB by
default.

| Pattern | Target | Delivery |
|---|---|---|
| Publish | A topic | Every subscriber to the topic or a parent of it |
| Request | A service, optionally one instance | One instance, rotating between them |
| Push | A service | One instance, distributed by ZeroMQ |

A subscription to `prices` receives `prices` and `prices.eur`, but not
`pricesheet`. An empty subscription receives everything.

## Sockets

| Socket | Direction | Used for |
|---|---|---|
| ROUTER (bound) | Inbound | Requests, and replies to them |
| DEALER (one per peer, created on first use) | Outbound | Sending requests, receiving replies |
| PUB (bound) | Outbound | Events |
| SUB (one, connected to every peer's PUB) | Inbound | Events |
| PULL (bound) | Inbound | Work |
| PUSH (one per target service) | Outbound | Work |

All bound sockets use ephemeral ports, which beacons announce. A node only binds
PUB or PULL if it publishes or accepts work. Handlers and topics are therefore
declared before the node starts, or the node sends an updated beacon.

## Threads

ZeroMQ sockets are not thread-safe, so each node has:

- **One I/O thread** that owns all sockets and the discovery socket. Application
  calls reach it through a queue.
- **One callback thread** that runs application handlers one at a time. A slow
  handler delays other handlers but not discovery or networking.

GUI applications must move from the callback thread to their UI thread
themselves.

## Logging

The libraries log messages they drop as warnings, and handler failures as
errors. A reply that arrives after its request has failed is expected, and is
not logged.

The C++ library reports to a callback that the application can set in the node's
options, and writes to standard error by default. The Python library uses the
`peerbus` logger of the standard `logging` module.

## Discovery

Each node sends a UDP multicast beacon every second and one immediately after
starting. The beacon carries the mesh, service, instance ID and ports. Receivers
take the peer's host address from the UDP packet.

| Event | Action |
|---|---|
| Beacon from an unknown instance | Add the peer and connect SUB if it publishes |
| Beacon with `leaving` set | Remove the peer at once |
| No beacon for 5 seconds | Remove the peer |
| Beacon from another mesh or protocol version | Ignore it |

**Static peers** are the fallback where multicast does not work. The
configuration lists the address of each peer's ROUTER socket, and the nodes
exchange the same information over it.

Configurable: mesh name, network interface, multicast group and port, beacon
interval, expiry time, and static peers. Machines with several network adapters
(VPN, Hyper-V, Docker) often need the interface set explicitly.

## Errors

Requests and pushes always take a timeout. The library never retries them,
because it cannot know whether the receiver already processed the message.

| Error | Raised by | Meaning |
|---|---|---|
| `TIMEOUT` | Caller | The request was sent but no reply arrived: it took too long, the peer disappeared or the node stopped. It may have been processed |
| `UNAVAILABLE` | Caller | The request was not sent: no suitable peer could take it in time, or the node stopped |
| `NOT_FOUND` | Receiver | No handler for the operation |
| `HANDLER_FAILED` | Receiver | The handler raised an error, or its reply could not be sent |
| `BUSY` | Receiver | The receiver's queue is full, or it is shutting down |

A message that cannot be parsed, or that has an unknown protocol version, is
dropped and logged.

A call made before any peer is known waits, within its timeout, for one to be
discovered. This hides the startup delay of discovery. Until discovery exists,
peers are added with `add_peer(service, address)`.

Requests return a future. A blocking call that waits on it is also provided.

## Reconnects and shutdown

- ZeroMQ reconnects broken TCP connections, backing off from 100 ms to 5 s.
- ZeroMQ transport heartbeats detect connections that are dead but not closed.
- A restarted process has a new instance ID and new ports. Peers treat it as a
  new peer and expire the old one.
- On clean shutdown a node sends a `leaving` beacon, then closes its sockets
  with a short linger.

## Where messages can be lost

| Situation | Result |
|---|---|
| Subscriber not yet connected | Events published meanwhile are missed |
| Subscriber too slow | Events are dropped at the high-water mark |
| Worker dies | Work queued for it is lost |
| Receiver dies during a request | Caller gets `TIMEOUT` |
| All workers busy and queues full | Push fails with `TIMEOUT` |

## Security

There is none yet. Anyone who can reach the network can join the mesh, read
messages and send them. Run PeerBus only on a trusted network.
