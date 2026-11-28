# Design decisions

Each entry records what was chosen, what it costs, and when to reconsider.

| # | Decision | Alternative | Cost of this choice | Reconsider when |
|---|---|---|---|---|
| 1 | Native library per language over a written protocol | C++ core with bindings | Discovery and protocol logic written three times | More languages are needed and behavior drifts |
| 2 | Own UDP multicast beacon | Zyre (ZeroMQ's discovery library) | We maintain discovery. In Java and Python, Zyre means separate reimplementations | We need groups or other Zyre features |
| 3 | No registry | Lightweight registry service | Multicast limits the mesh to one subnet | The mesh must span subnets or cloud networks |
| 4 | Full mesh, peer DEALER sockets created on first use | Relay or proxy nodes | Connections grow with the square of the node count | Well beyond 50 nodes |
| 5 | Protobuf envelope, opaque payload | JSON or MessagePack envelope | Code generation in every build | Not expected |
| 6 | Payload in its own frame | Payload as an envelope field | One more frame to validate | Not expected |
| 7 | Separate sockets per pattern | One ROUTER for everything | Up to three ports per node | Firewalls require a single port |
| 8 | At-most-once delivery, no automatic retries | Acknowledgements and retries | Applications handle loss and duplicates | A use case needs guaranteed delivery |
| 9 | One I/O thread and one callback thread | Handler thread pool, async APIs | Slow handlers delay each other | Throughput or latency measurements require it |
| 10 | No security | CurveZMQ | Trusted networks only | Before any use on an untrusted network |
| 11 | Apache-2.0 license | MIT | Longer license text | Not expected |

## Dependency licenses

PeerBus is Apache-2.0. Its dependencies keep their own licenses. Check them
before distributing binaries, in particular libzmq and JeroMQ (MPL-2.0).

## Open items

- The Java package `io.peerbus` is a placeholder. Publishing to Maven Central
  requires a namespace you control.
- Availability of the name `PeerBus` on PyPI, Maven Central, vcpkg and GitHub
  has not been checked.
