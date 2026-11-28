# Echo

A Python client sends a request to a C++ server at a fixed address.

First build the C++ and Python libraries as described in the
[README](../../README.md). Then, from the repository root, start the server:

```sh
build/windows-debug/examples/echo/peerbus_echo_server    # or linux-debug
```

In a second terminal, with the Python virtual environment active:

```sh
python examples/echo/client.py "hello from Python"
```

```
echo-server replied: hello from Python
```

Without a running server, the client prints `UnavailableError`. Both programs
use `tcp://127.0.0.1:5555` by default. To change it, pass the address to the
server as its argument and to the client with `--address`.
