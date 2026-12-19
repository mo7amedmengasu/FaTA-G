# FaTA-G

FaTA-G is a C++17 work in progress for combinational ISCAS BENCH circuits. The target behavior is defined in `FaTA-G_spec_v2.pdf`. The current executable is a parser and logic simulation demo; the full ATPG command line and reports described in the specification are not implemented yet.

## Build and run on Linux

Requirements: CMake 3.21 or newer, a C++17 compiler, and `make`. From the repository root:

```sh
cmake --preset linux && cmake --build --preset linux
```

Run the current demo with a BENCH file and an optional input vector. The vector has one `0`, `1`, or `X` per primary input in declaration order:

```sh
./build/linux/fata-g benchmarks/c17.bench 10100
```

Omitting the vector prints the scanner output and circuit graph. Omitting the file uses `benchmarks/c17.bench`; run that form from the repository root. The executable prints simulation results to standard output. It does not yet accept `--mode`, `--vectors`, or report options.

Run the test suite with:

```sh
ctest --preset linux
```

The logic simulator test compares every file in `benchmarks/` against a CircuitGraph SAT reference. It checks all 32 c17 input vectors and eight deterministic vectors for each larger circuit. To create the reference environment on Linux:

```sh
python3.11 -m venv refrence_logic_simulatir/logic-sim-env
refrence_logic_simulatir/logic-sim-env/bin/python -m pip install circuitgraph==0.2.1 python-sat
```

The existing local environment is used automatically when present. If your reference Python is elsewhere, configure with `-DFATAG_REFERENCE_PYTHON=/path/to/python`.

The Linux preset uses CMake's Unix Makefiles generator and the system C++ compiler. The build directory is `build/linux`, separate from the Windows build directory. GCC 8 requires a separate `stdc++fs` link for the fault-generator test; CMake adds it automatically for that compiler version.

## Windows build

The existing MSYS2 MinGW-w64 preset remains available:

```sh
cmake --preset mingw64 && cmake --build --preset mingw64
ctest --preset mingw64
```

It expects MSYS2 at `C:/msys64` and Ninja installed. The VS Code default build task selects the Linux preset on Linux and the MinGW preset on Windows.

## Current code

- `src/parser`: scanner and BENCH parser with source locations and error codes.
- `src/circuit`: resolves nets, builds fanout, orders gates, and computes levels.
- `src/simulator`: two-valued and three-valued good-circuit simulation for the required gate types.
- `src/fault`: generates uncollapsed stem and fanout-branch SA0/SA1 fault sites.
- `src/test`: unit and benchmark tests, including exhaustive c17 vectors and fault-site checks.

The test code exercises serial fault effects by rewiring copies of circuits. The production fault simulator, structural fault collapsing, complete ATPG, coverage metrics, text/JSON reporting, and the specification's final CLI are still to be built. Current tests validate the implemented modules; they do not establish full specification compliance.
