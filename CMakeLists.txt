cmake_minimum_required(VERSION 3.21)
project(FaTA-G LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(fata-g-diagnostics STATIC src/diagnostics/errors.cpp)
target_include_directories(fata-g-diagnostics PUBLIC src)

add_library(fata-g-scanner STATIC src/parser/scanner.cpp)
target_link_libraries(fata-g-scanner PUBLIC fata-g-diagnostics)

add_library(fata-g-parser STATIC src/parser/parser.cpp)
target_link_libraries(fata-g-parser PUBLIC fata-g-diagnostics PRIVATE fata-g-scanner)

add_library(fata-g-circuit STATIC src/circuit/circuit_builder.cpp)
target_link_libraries(fata-g-circuit PUBLIC fata-g-diagnostics)

add_library(fata-g-simulator STATIC src/simulator/logic_simulator.cpp)
target_include_directories(fata-g-simulator PUBLIC src)

add_library(fata-g-fault STATIC src/fault/fault_generator.cpp)
target_include_directories(fata-g-fault PUBLIC src)

add_executable(fata-g src/main.cpp)
target_link_libraries(fata-g PRIVATE fata-g-scanner fata-g-parser fata-g-circuit fata-g-simulator)

include(CTest)
if(BUILD_TESTING)
    set(c17_bench "${CMAKE_CURRENT_SOURCE_DIR}/src/benchmarks/c17.bench")
    set(c432_bench "${CMAKE_CURRENT_SOURCE_DIR}/src/benchmarks/c432.bench")

    add_executable(test_scanner src/test/test_scanner.cpp)
    target_link_libraries(test_scanner PRIVATE fata-g-scanner)
    add_test(NAME scanner COMMAND test_scanner "${c17_bench}" "${c432_bench}")

    add_executable(test_parser src/test/test_parser.cpp)
    target_link_libraries(test_parser PRIVATE fata-g-parser)
    add_test(NAME parser COMMAND test_parser "${c17_bench}")

    add_executable(test_circuit_builder src/test/test_circuit_builder.cpp)
    target_link_libraries(test_circuit_builder PRIVATE fata-g-circuit fata-g-parser)
    add_test(NAME circuit_builder COMMAND test_circuit_builder "${c17_bench}" "${c432_bench}")

    add_executable(test_logic_simulator src/test/test_logic_simulator.cpp)
    target_link_libraries(test_logic_simulator PRIVATE fata-g-simulator fata-g-circuit fata-g-parser)
    add_test(NAME logic_simulator COMMAND test_logic_simulator "${c17_bench}" "${c432_bench}")

    add_executable(test_fault_generator src/test/test_fault_generator.cpp)
    target_link_libraries(test_fault_generator PRIVATE
        fata-g-fault fata-g-circuit fata-g-parser fata-g-simulator)
    file(GLOB_RECURSE fault_benchmarks CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/benchmarks/*.bench")
    add_test(NAME fault_generator COMMAND test_fault_generator ${fault_benchmarks})
endif()
