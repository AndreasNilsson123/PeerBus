# Interoperability tests

| Path | Contents |
|---|---|
| `test_echo.py` | Starts the C++ echo server and calls it from Python |
| `vectors/*.textproto` | Expected envelopes, readable |
| `vectors/*.bin` | The same envelopes, serialized |
| `make_vectors.py` | Writes the `.bin` files |

Build the C++ code and set up the Python library, then run from the repository
root:

```sh
python -m pytest interop
```

If the server is not in the default build directory, set `PEERBUS_ECHO_SERVER`
to its path.

## Test vectors

The C++ and Python unit tests check that each `.bin` file decodes to the fields
in its `.textproto` file. Java joins in milestone M3. Vectors are compared by
their parsed fields, because Protobuf does not guarantee identical bytes across
implementations.

The `.bin` files fix the wire format. Regenerate them only to add a vector or
after an intended protocol change.
