// Answers the "echo" operation with the payload it receives.
//
// Usage: peerbus_echo_server [address]
#include <chrono>
#include <exception>
#include <iostream>
#include <string>

#include <zmq.hpp>

#include "peerbus/request_server.hpp"

int main(int argc, char* argv[]) {
    const std::string address = argc > 1 ? argv[1] : "tcp://127.0.0.1:5555";

    try {
        zmq::context_t context;
        peerbus::RequestServer server(
            context, address, "echo-server", "echo",
            [](const peerbus::Message& request) { return request; });

        // The interoperability tests read this line to learn the address.
        std::cout << "listening on " << server.endpoint() << std::endl;

        // Runs until the process is stopped, for example with Ctrl+C.
        while (true) {
            server.poll_once(std::chrono::seconds(1));
        }
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << std::endl;
        return 1;
    }
}
