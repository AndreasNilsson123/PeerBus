cmake_minimum_required(VERSION 3.21)
project(PeerBus VERSION 0.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(CTest)

option(PEERBUS_BUILD_EXAMPLES "Build the example programs" ON)

add_subdirectory(cpp)

if(PEERBUS_BUILD_EXAMPLES)
    add_subdirectory(examples/echo)
endif()
