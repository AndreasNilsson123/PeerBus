add_executable(peerbus_echo_server server.cpp)
target_link_libraries(peerbus_echo_server PRIVATE peerbus::peerbus)
