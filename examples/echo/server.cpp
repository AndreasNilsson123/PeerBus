// Answers the "echo" operation with the payload it receives.
//
// Usage: peerbus_echo_server [address]
#include <chrono>
#include <exception>
#include <iostream>
#include <string>
#include <thread>

#include "peerbus/node.hpp"

int main(int argc, char* argv[]) {
    const std::string address = argc > 1 ? argv[1] : "tcp://127.0.0.1:5555";

    try {
        peerbus::Node node("echo-server", {address});
        node.serve("echo", [](const peerbus::Message& request) { return request; });
        node.start();

        // The interoperability tests read this line to learn the address.
        std::cout << "listening on " << node.endpoint() << std::endl;

        // The node's threads do the work until the process is stopped, for
        // example with Ctrl+C.
        while (true) {
            std::this_thread::sleep_for(std::chrono::hours(1));
        }
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << std::endl;
        return 1;
    }
}
