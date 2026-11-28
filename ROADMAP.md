# Roadmap

## Integration approach

1. **Contract first.** Change `proto/` and `docs/wire-protocol.md` before the
   code that depends on them.
2. **Thin slices across languages.** Each milestone delivers one capability that
   works between languages, instead of finishing one library at a time.
3. **Python and C++ first, then Java.** The first two settle the protocol. Java
   then confirms that the written specification is enough on its own.
4. **Interoperability tests gate every milestone.** Each test starts real
   processes in different languages and checks what they exchange.
5. **Explicit addresses before discovery.** Messaging is proven on fixed
   addresses, so discovery problems stay separate from messaging problems.

A milestone is done when its exit criteria pass in CI on Windows and Linux.
Each step is meant to be one reviewable change.

## M0: Project setup

- [x] Architecture, wire protocol and design decisions
- [x] Draft `.proto` files
- [x] Build files and a smoke test for each language
- [x] CI workflow
- [x] First CI run passes on Windows and Linux

**Exit:** every library builds, generates Protobuf code and passes its smoke test.

## M1: First message between two languages

A Python client sends a request to a C++ server at a fixed address.

- [x] Shared test vectors: serialized envelopes in `interop/vectors/` that the
      C++ and Python libraries read and reproduce field for field (Java follows
      in M3)
- [x] C++: ROUTER server that answers one operation
- [x] Python: DEALER client with a timeout
- [x] Example: `examples/echo`
- [x] Interoperability tests, added to CI
- [x] C++ and interoperability tests pass on Windows and Linux

**Exit:** the Python client receives the C++ reply. It gets `UNAVAILABLE` when
no server runs, and `TIMEOUT` when a server does not reply.

## M2: Node and request/reply (current)

- [ ] C++ node with its I/O and callback threads, start and stop
- [ ] C++ request/reply with handlers, futures, `add_peer` and all error codes
- [ ] Python node
- [ ] Python request/reply
- [ ] Name validation, payload limit and logging
- [ ] Interoperability tests in both directions

**Exit:** both directions work between C++ and Python, including concurrent
requests, every error code and clean shutdown.

## M3: Java

1. Envelope and framing, checked against the test vectors.
2. Node and request/reply.
3. Add Java to the interoperability matrix.

**Exit:** request/reply passes for every caller and server language pair. Any
gap found in the specification is fixed there.

## M4: Publish/subscribe and push/pull

1. Publish/subscribe in all three languages.
2. Push/pull in all three languages.
3. High-water mark settings and documented drop behavior.

**Exit:** topic filtering matches in all languages, and work is distributed
across workers written in different languages.

## M5: Multicast discovery

1. Beacon send and receive, peer table and expiry.
2. Requests and pushes addressed by service name, with instance selection.
3. Interface, mesh and timing configuration.
4. Test on Windows with several network adapters.

**Exit:** the examples run with no configured addresses.

## M6: Resilience

1. Reconnect, transport heartbeats and `leaving` beacons.
2. Failing pending calls when a peer disappears.
3. Tests that kill, restart and pause processes.

**Exit:** the mesh recovers from every failure test without restarting the
surviving nodes.

## M7: Static peers

1. `HELLO` exchange and static configuration.
2. Tests with multicast disabled.

**Exit:** all patterns work with discovery turned off.

## M8: First release (0.1.0)

1. API documentation and a getting-started guide per language.
2. A desktop GUI example.
3. Measure throughput and latency against the scale targets.
4. Packaging, versioning, changelog and contribution guide.

**Exit:** a new user can follow the guide from a clean machine and exchange
messages between two languages.

## Later, not planned

Encryption and authentication, persistence, guaranteed delivery, routing across
subnets, browser gateway, other languages.
