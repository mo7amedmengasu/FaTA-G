cmake_minimum_required(VERSION 3.21)
project(FaTA-G LANGUAGES CXX)

add_library(fata-g-scanner STATIC src/parser/scanner.cpp src/parser/errors.cpp)
target_include_directories(fata-g-scanner PUBLIC src)
target_compile_features(fata-g-scanner PUBLIC cxx_std_17)
set_target_properties(fata-g-scanner PROPERTIES CXX_EXTENSIONS OFF)

add_library(fata-g-parser STATIC src/parser/parser.cpp)
target_link_libraries(fata-g-parser PUBLIC fata-g-scanner)
set_target_properties(fata-g-parser PROPERTIES CXX_EXTENSIONS OFF)

add_library(fata-g-circuit STATIC src/circuit/circuit.cpp src/circuit/circuit_builder.cpp)
target_link_libraries(fata-g-circuit PUBLIC fata-g-parser)
set_target_properties(fata-g-circuit PROPERTIES CXX_EXTENSIONS OFF)

add_executable(fata-g src/main.cpp)
target_link_libraries(fata-g PRIVATE fata-g-circuit)
set_target_properties(fata-g PROPERTIES CXX_EXTENSIONS OFF)

include(CTest)
if(BUILD_TESTING)
    add_executable(test_scanner src/test/test_scanner.cpp)
    target_link_libraries(test_scanner PRIVATE fata-g-scanner)
    set_target_properties(test_scanner PROPERTIES CXX_EXTENSIONS OFF)
    add_test(NAME scanner COMMAND test_scanner
        "${CMAKE_CURRENT_SOURCE_DIR}/src/benchmarks/c17.bench"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/benchmarks/c432.bench")

    add_executable(test_parser src/test/test_parser.cpp)
    target_link_libraries(test_parser PRIVATE fata-g-parser)
    set_target_properties(test_parser PROPERTIES CXX_EXTENSIONS OFF)
    add_test(NAME parser COMMAND test_parser
        "${CMAKE_CURRENT_SOURCE_DIR}/src/benchmarks/c17.bench"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/benchmarks/c432.bench")

    add_executable(test_circuit src/test/test_circuit.cpp)
    target_link_libraries(test_circuit PRIVATE fata-g-circuit)
    set_target_properties(test_circuit PROPERTIES CXX_EXTENSIONS OFF)
    add_test(NAME circuit COMMAND test_circuit
        "${CMAKE_CURRENT_SOURCE_DIR}/src/benchmarks/c17.bench")
endif()
