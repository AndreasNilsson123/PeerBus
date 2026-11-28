# PeerBus

Brokerless messaging on ZeroMQ. Services and desktop applications written in
C++, Java and Python communicate directly with each other as a peer-to-peer
mesh.

> **Status: early development (milestone M2).** C++ programs can send and answer
> requests, and a Python client can send them, between fixed addresses.
> Discovery, publish/subscribe, push/pull and the Java library do not exist yet.
> See the [roadmap](ROADMAP.md).

> **No security.** There is no authentication or encryption. Use PeerBus only on
> a trusted network.

## Planned features

- Publish/subscribe, request/reply and push/pull
- Automatic discovery by UDP multicast, with static peers as a fallback
- A language-neutral wire protocol based on Protocol Buffers
- At-most-once delivery
- Windows and Linux

## Documentation

- [Architecture](docs/architecture.md)
- [Wire protocol](docs/wire-protocol.md)
- [Design decisions](docs/decisions.md)
- [Roadmap](ROADMAP.md)
- [Echo example](examples/echo/README.md)

## Repository layout

| Path | Contents |
|---|---|
| `proto/` | Message definitions shared by all languages |
| `cpp/` | C++ library and tests |
| `java/` | Java library and tests |
| `python/` | Python library and tests |
| `interop/` | Cross-language tests |
| `examples/` | Example applications |
| `docs/` | Design documentation |

## Building

Each language builds separately. Run the commands from the repository root.

### C++

Requirements: CMake 3.21 or later, Ninja, [vcpkg](https://github.com/microsoft/vcpkg)
with `VCPKG_ROOT` set to its directory, and either Visual Studio 2022 or later
(Windows) or GCC (Linux). The first configure builds the dependencies, which
takes several minutes.

On Windows, use a "x64 Native Tools Command Prompt". It may set `VCPKG_ROOT` to
the copy bundled with Visual Studio, so check the variable before configuring.
An old bundled copy can fail with download errors (HTTP 404). Use your own,
up-to-date clone, and delete `build/` after changing `VCPKG_ROOT`.

```sh
cmake --preset windows-debug      # or linux-debug
cmake --build --preset windows-debug
ctest --preset windows-debug
```

In CLion, add a Visual Studio toolchain, set `VCPKG_ROOT`, and enable the preset
under **Settings > Build, Execution, Deployment > CMake**.

### Java

Requirements: JDK 17 or later.

```sh
cd java
./gradlew build                   # Windows: .\gradlew.bat build
```

### Python

Requirements: Python 3.10 or later.

```sh
cd python
python -m venv .venv
source .venv/bin/activate         # Windows: .venv\Scripts\activate
python -m pip install -e ".[dev]"
python scripts/generate_proto.py
python -m pytest
```

Run `generate_proto.py` again after changing a `.proto` file.

### Interoperability tests

These need the C++ build and the Python environment from above.

```sh
python -m pytest interop
```

## License

[Apache License 2.0](LICENSE). Dependencies keep their own licenses.
