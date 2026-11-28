# Interoperability tests

No tests exist yet. Milestone M1 adds:

- `vectors/`: serialized envelopes that every library must read and reproduce
  field for field.
- A runner that starts processes in different languages and checks what they
  exchange.

Vectors are compared by their parsed fields, because Protobuf does not guarantee
identical bytes across implementations. See [ROADMAP.md](../ROADMAP.md).
