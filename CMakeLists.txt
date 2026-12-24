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

add_library(fata-g-fault-simulator STATIC
    src/simulator/fault/fault_simulator.cpp
    src/simulator/fault/simulation_core.cpp
    src/simulator/fault/strategies/serial_strategy.cpp
    src/simulator/fault/strategies/parallel_pattern_strategy.cpp
    src/simulator/fault/strategies/parallel_fault_strategy.cpp)
target_include_directories(fata-g-fault-simulator PUBLIC src)
target_link_libraries(fata-g-fault-simulator PUBLIC fata-g-simulator)

add_library(fata-g-fault STATIC src/fault/fault_generator.cpp)
target_include_directories(fata-g-fault PUBLIC src)

add_library(fata-g-fault-collapser STATIC src/fault/fault_collapser.cpp)
target_include_directories(fata-g-fault-collapser PUBLIC src)

add_library(fata-g-atpg STATIC
    src/atpg/atpg_engine.cpp
    src/atpg/implication.cpp
    src/atpg/incremental_implication.cpp
    src/atpg/pattern_compactor.cpp
    src/atpg/strategies/search.cpp
    src/atpg/strategies/podem_strategy.cpp
    src/atpg/strategies/fan_strategy.cpp
    src/atpg/fan/engine.cpp
    src/atpg/strategies/sat_strategy.cpp
    src/atpg/sat/solver.cpp
    src/atpg/sat/miter.cpp
    src/atpg/strategies/d_algorithm_strategy.cpp)
target_include_directories(fata-g-atpg PUBLIC src)
target_link_libraries(fata-g-atpg PUBLIC fata-g-fault-simulator)

add_library(fata-g-report STATIC
    src/report/coverage_analyzer.cpp
    src/report/text_reporter.cpp
    src/report/json_reporter.cpp)
target_include_directories(fata-g-report PUBLIC src)
target_link_libraries(fata-g-report PUBLIC fata-g-atpg)

add_executable(fata-g src/main.cpp)
target_link_libraries(fata-g PRIVATE fata-g-scanner fata-g-parser fata-g-circuit
    fata-g-simulator fata-g-atpg fata-g-report fata-g-fault-collapser fata-g-fault)

include(CTest)
if(BUILD_TESTING)
    set(c17_bench "${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/c17.bench")
    set(c432_bench "${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/c432.bench")
    file(GLOB fault_benchmarks CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/*.bench")

    set(FATAG_REFERENCE_PYTHON "" CACHE FILEPATH
        "Python interpreter with circuitgraph and python-sat for simulator tests")
    if(NOT FATAG_REFERENCE_PYTHON)
        if(WIN32)
            set(reference_venv_python
                "${CMAKE_CURRENT_SOURCE_DIR}/refrence_logic_simulator/logic-sim-env/Scripts/python.exe")
        else()
            set(reference_venv_python
                "${CMAKE_CURRENT_SOURCE_DIR}/refrence_logic_simulator/logic-sim-env/bin/python")
        endif()
        if(EXISTS "${reference_venv_python}")
            set(FATAG_REFERENCE_PYTHON "${reference_venv_python}")
        else()
            find_package(Python3 COMPONENTS Interpreter REQUIRED)
            set(FATAG_REFERENCE_PYTHON "${Python3_EXECUTABLE}")
        endif()
    endif()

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
    add_test(NAME logic_simulator COMMAND "${FATAG_REFERENCE_PYTHON}"
        "${CMAKE_CURRENT_SOURCE_DIR}/refrence_logic_simulator/test_sim.py"
        "$<TARGET_FILE:test_logic_simulator>" ${fault_benchmarks})

    add_executable(test_fault_generator src/test/test_fault_generator.cpp)
    target_link_libraries(test_fault_generator PRIVATE
        fata-g-fault fata-g-circuit fata-g-parser fata-g-simulator)
    # GCC 8 keeps std::filesystem in a separate library. GCC 9+ and other
    # supported toolchains provide it through the standard C++ library.
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9)
        target_link_libraries(test_fault_generator PRIVATE stdc++fs)
    endif()
    add_test(NAME fault_generator COMMAND test_fault_generator ${fault_benchmarks})

    add_executable(test_fault_collapser src/test/test_fault_collapser.cpp)
    target_link_libraries(test_fault_collapser PRIVATE
        fata-g-fault-collapser fata-g-fault fata-g-circuit fata-g-parser)
    add_test(NAME fault_collapser COMMAND test_fault_collapser ${fault_benchmarks})

    find_program(FATAG_ATALANTA_EXECUTABLE NAMES atalanta)
    if(FATAG_ATALANTA_EXECUTABLE)
        add_test(NAME fault_collapser_atalanta COMMAND "${FATAG_REFERENCE_PYTHON}"
            "${CMAKE_CURRENT_SOURCE_DIR}/scripts/compare_atalanta.py"
            "${FATAG_ATALANTA_EXECUTABLE}"
            "$<TARGET_FILE:test_fault_collapser>" ${fault_benchmarks})
    endif()

    add_executable(test_fault_simulator src/test/test_fault_simulator.cpp)
    target_link_libraries(test_fault_simulator PRIVATE fata-g-fault-simulator
        fata-g-fault fata-g-circuit fata-g-parser)
    add_test(NAME fault_simulator COMMAND test_fault_simulator ${fault_benchmarks})

    add_executable(test_atpg src/test/test_atpg.cpp)
    target_link_libraries(test_atpg PRIVATE fata-g-atpg fata-g-fault fata-g-circuit fata-g-parser)
    add_test(NAME atpg COMMAND test_atpg "${c17_bench}")
    add_test(NAME atpg_reporting COMMAND "${FATAG_REFERENCE_PYTHON}"
        "${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_atpg_reporting.py"
        "$<TARGET_FILE:fata-g>" "${c17_bench}")
    # The JSON companion must match schema/fatag-report.schema.json and agree
    # with every section 8.2 line of the text report it was produced with.
    add_test(NAME report_schema COMMAND "${FATAG_REFERENCE_PYTHON}"
        "${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_report_json.py"
        "$<TARGET_FILE:fata-g>" "${c17_bench}")
    add_test(NAME report_schema_collapse_none COMMAND "${FATAG_REFERENCE_PYTHON}"
        "${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_report_json.py"
        "$<TARGET_FILE:fata-g>" "${c432_bench}" --collapse none --no-drop)
    add_test(NAME report_schema_sat COMMAND "${FATAG_REFERENCE_PYTHON}"
        "${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_report_json.py"
        "$<TARGET_FILE:fata-g>" "${c432_bench}" --algorithm sat)

    add_test(NAME d_atpg_c432 COMMAND "${FATAG_REFERENCE_PYTHON}"
        "${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_d_atpg_c432.py"
        "$<TARGET_FILE:fata-g>" "${c432_bench}")
    add_test(NAME fan_atpg_c432 COMMAND "${FATAG_REFERENCE_PYTHON}"
        "${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_fan_atpg_c432.py"
        "$<TARGET_FILE:fata-g>" "${c432_bench}")
endif()

add_executable(fault_simulation_benchmark src/benchmarks/fault_simulation_benchmark.cpp)
target_link_libraries(fault_simulation_benchmark PRIVATE fata-g-fault-simulator
    fata-g-fault-collapser fata-g-fault fata-g-circuit fata-g-parser)
