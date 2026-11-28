find_package(ZeroMQ CONFIG REQUIRED)
find_package(cppzmq CONFIG REQUIRED)
find_package(protobuf CONFIG REQUIRED)

# Generated Protobuf code, shared by all C++ targets.
set(PEERBUS_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${PEERBUS_GENERATED_DIR}")

add_library(peerbus_proto STATIC
    "${PROJECT_SOURCE_DIR}/proto/peerbus/v1/discovery.proto"
    "${PROJECT_SOURCE_DIR}/proto/peerbus/v1/envelope.proto")
protobuf_generate(
    TARGET peerbus_proto
    IMPORT_DIRS "${PROJECT_SOURCE_DIR}/proto"
    PROTOC_OUT_DIR "${PEERBUS_GENERATED_DIR}")
target_include_directories(peerbus_proto PUBLIC "${PEERBUS_GENERATED_DIR}")
target_link_libraries(peerbus_proto PUBLIC protobuf::libprotobuf)

# libzmq may be built as a shared or a static library.
if(TARGET libzmq-static)
    set(PEERBUS_CPPZMQ_TARGET cppzmq-static)
else()
    set(PEERBUS_CPPZMQ_TARGET cppzmq)
endif()

add_library(peerbus STATIC src/request_server.cpp)
add_library(peerbus::peerbus ALIAS peerbus)
target_include_directories(peerbus PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(peerbus PUBLIC peerbus_proto ${PEERBUS_CPPZMQ_TARGET})

if(BUILD_TESTING)
    find_package(GTest CONFIG REQUIRED)
    include(GoogleTest)

    add_executable(peerbus_tests
        tests/request_server_test.cpp
        tests/smoke_test.cpp
        tests/vectors_test.cpp)
    target_compile_definitions(peerbus_tests PRIVATE
        PEERBUS_VECTOR_DIR="${PROJECT_SOURCE_DIR}/interop/vectors")
    target_link_libraries(peerbus_tests PRIVATE peerbus::peerbus GTest::gtest_main)
    gtest_discover_tests(peerbus_tests)
endif()
