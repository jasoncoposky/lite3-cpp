# Morphe (formerly lite3-cpp)
![Morphe logo](assets/lite3_cpp_logo.jpg)
A Telos-verified, zero-copy C++20 B-tree serialization library (evolution of the [lite3.io](https://lite3.io/) format).

## Quick Start

```bash
git clone https://github.com/jasoncoposky/lite3-cpp && cd lite3-cpp
./bootstrap.sh
```

`./bootstrap.sh` automatically resolves `yyjson` (reusing a local sibling checkout when present or fetching `0.10.0` via CMake `FetchContent`), enables the Z3-verified Telos Waves 1–4 core when `TELOS_ROOT` / `telos` is available (gracefully falling back to pure C++20 otherwise), builds in Release mode, and runs CTest.

You can also use CMake presets directly (`default`, `telos`, or `cpp-only`):

```bash
cmake --preset default && cmake --build --preset default && ctest --preset default
```

## Features
*   **Z3-Verified Telos Core (`telos/`, Waves 1–4)**: `main` runs on **8 formally verified Telos modules** (`morphe_hash`, `morphe_hex`, `morphe_key_tag`, `morphe_node_layout`, `morphe_btree_read`, `morphe_node_write`, `morphe_btree_write`, `morphe_iter`) with **1,801 Z3 verification conditions (VCs)** and **33/33 path-complete tests**, backed by an automatic C++ fallback (`LITE3CPP_USE_TELOS=OFF`, legacy C++ archived on branch `cpp`).
*   **Zero-Breakage Morphe C++20 & CMake API**: Include `<morphe/morphe.hpp>` (`namespace morphe`, `morphe::Buffer`, `morphe::BufferView`, `morphe::Document`, `morphe::json`, `morphe::utils`, `morphe::literals`) and link `morphe::morphe` or `morphe` in CMake—while preserving 100% backward compatibility with `lite3-cpp` and `lite3cpp::*`.
*   **Modern C++ API**: Intuitive `Document`, `Value`, `Object`, `Array` proxies (`doc["key"] = 42`), plus compile-time key hashing (`"key"_hk`).
*   **Zero-Copy**: Operates directly on mutation-friendly B-Tree buffers, with a 16-byte trivially-copyable/destructible `BufferView` (including `noexcept` `ViewIterator`) for zero-overhead read-only hot paths.
*   **Zero-Parse & In-Place Mutation**: Read/Modify/Write, tombstone `erase()` + `compact()`, aligned binary slabs (`set_bytes_aligned_uninitialized` / `try_get_bytes_mut`), and scratch-reusing `from_json_into()` without deserializing the entire document.

## Ecosystem Architecture

| Component | Legacy / Repo Name | Role in the Stack |
| :--- | :--- | :--- |
| **Morphe** | `lite3-cpp` (`morphe::morphe`) | Telos-verified, zero-copy mutable B-tree binary format & C++20 API (`<morphe/morphe.hpp>`) |
| **MorpheKV** | `L3KV` (`morphekv::engine`) | Persistent geo-distributed key-value store with direct append-only WAL & zero-copy shard scans |
| **MorpheKVG** | `l3kvg` (`morphekvg::engine`) | Federated sharded property graph mesh with bifurcated native adjacency substrate & SIMD filtering |
| **Dendron** | `project_dendron` | Zero-allocation active-data compute substrate: AST/bytecode VM, zero-copy lenses, Active Objects & synthesis |
| **Insight** | `project_insight` | Generalized code indexer, CFG/DFG/SDG static analysis (IFDS/IDE/Concurrency), and C++ → Telos migration bridge |
| **Lithos** | `project_lithos` | Split-plane data management control plane with Merkle dataset versioning, POSIX/S3/iRODS access & policy sets |
| **Telos** | `project_telos` | Proof-carrying AST-to-LLVM 18 synthesis compiler & Z3/IFDS/borrow verification engine (zero Clang dependency) |
| **Prisma** | `project_prisma` | Standalone ESM multi-lens `<prisma-canvas>` Web Component visualizing Lithos, Dendron, Telos & MorpheKVG graphs |

## Quick Usage (Morphe CMake Alias & Umbrella Header)

```cmake
# Link via the Morphe alias (100% compatible with `lite3-cpp`):
target_link_libraries(my_app PRIVATE morphe::morphe)
```

```cpp
#include <morphe/morphe.hpp>

using namespace morphe::literals;

morphe::Document doc;
doc.root_obj()["version"] = static_cast<int64_t>(1);
auto view = doc.buffer().view();
auto ver = view.try_get_i64(0, "version"_hk);
std::string json = morphe::json::to_json_string(doc.buffer());
```

## Configuration & Performance

High-performance applications can disable the observability subsystem at compile time to eliminate all overhead (zero-cost).

### CMake Options

| Option | Default | Description |
| :--- | :--- | :--- |
| `MORPHE_USE_TELOS` / `LITE3CPP_USE_TELOS` | `AUTO` | Link the Z3-verified Telos Waves 1–4 static core (`telos/`, 8 modules, 1,801 VCs). `MORPHE_USE_TELOS` forwards into `LITE3CPP_USE_TELOS` when set. `AUTO` enables Telos when `TELOS_ROOT/cmake/TelosMacros.cmake` and the `telos` binary are available (falling back to C++ otherwise); `ON` requires Telos; `OFF` builds pure C++. |
| `TELOS_ROOT` | `../../project_telos` | Path to `project_telos` containing `cmake/TelosMacros.cmake` (also respects `$ENV{TELOS_ROOT}`). |
| `YYJSON_DIR` | `../../yyjson` (if present) | Optional path to a local `yyjson` checkout (also checks `../yyjson`); automatically fetches `yyjson 0.10.0` via `FetchContent` when absent. |
| `LITE3CPP_DISABLE_OBSERVABILITY` | `ON` | If `ON`, all logging/metrics calls are no-ops. Set to `OFF` to enable. |
| `LITE3CPP_BUILD_COMPARE_BENCHMARK` | `OFF` | Build the optional 6-library head-to-head comparison benchmark (`benchmark/compare_benchmark.cpp`). |

**To enable observability:**
```bash
cmake -DLITE3CPP_DISABLE_OBSERVABILITY=OFF ..
```

### Measured Performance (`Release -O3`, `LITE3CPP_DISABLE_OBSERVABILITY=ON`)
7-trial medians from `benchmark/compare_benchmark.cpp` comparing `lite3-cpp` against upstream C `lite3` (`v1.1.0`), `FlexBuffers` (`v25.2.10`), ArangoDB `VelocyPack`, `simdjson` (`v4.6.9`), and `yyjson` (lower latency is better):

| Workload | `lite3-cpp` *(prehash/`_hk`)* | `lite3 (C)` *(prehash)* | `FlexBuffers` | `VelocyPack` | `simdjson` | `yyjson` |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| **Cold wrap + 1 lookup (64 keys)** | 28.06 ns *(**18.18 ns**)* | 35.83 ns *(26.32 ns)* | 42.28 ns | 88.73 ns | 704.82 ns *(OD)* | 1,380.02 ns |
| **Hot i64 lookup (64 keys)** | 28.22 ns *(**19.09 ns**)* | 36.46 ns *(28.36 ns)* | 35.59 ns | 97.68 ns | 141.74 ns *(DOM)* | 110.14 ns |
| **Hot i64 lookup (1,000 keys)** | 73.86 ns *(**34.00 ns**)* | 75.94 ns *(39.87 ns)* | 123.74 ns | 254.28 ns | 2,270.18 ns *(DOM)* | 1,470.91 ns |
| **Hot string lookup (64 keys)** | 29.35 ns *(**18.33 ns**)* | 34.48 ns *(26.27 ns)* | 38.90 ns | 83.09 ns | 138.06 ns *(DOM)* | 120.19 ns |
| **Miss lookup (64 keys)** | 28.25 ns *(**14.50 ns**)* | 34.08 ns *(19.39 ns)* | 30.07 ns | 125.49 ns | — | 46.04 ns |
| **Read-Modify-Write (64 keys -> wire)** | 38.79 ns *(**32.48 ns**)* | 41.09 ns *(**31.45 ns**)* | 14,480.31 ns | 5,357.96 ns | — | 2,874.43 ns |
| **4-hop nested lookup** | **65.61 ns** | 99.52 ns | 120.00 ns | 199.76 ns | 222.11 ns *(OD)* | **15.47 ns** *(DOM)* |
| **Build 64-key obj -> wire** | 3,662.59 ns | 3,121.99 ns | 13,730.54 ns | 5,480.09 ns | — | **1,876.09 ns** |
| **JSON Encode (64 keys -> text)** | 2,790.37 ns | 3,779.10 ns | 13,387.75 ns | 9,387.04 ns | — | **774.67 ns** |
| **JSON Decode (64 keys -> bin/DOM)** | 4,971.11 ns | 4,730.78 ns | — | 6,529.87 ns | **1,123.45 ns** | 1,189.13 ns |
| **Array build (1,000 int64s)** | 27,667.13 ns | 32,503.04 ns | 10,961.24 ns | 20,102.00 ns | — | **9,215.53 ns** |
| **Array random access (1,000 int64s)** | 48.89 ns | 53.52 ns | **2.38 ns** | 22.06 ns | — | 2.94 ns |
| **Array iteration (1,000 int64s)** | 6,479.28 ns *(ViewIter)* | 12,828.08 ns | 1,289.09 ns | 5,709.56 ns | — | **969.63 ns** |
| **Object iteration (64 keys)** | 601.94 ns *(ViewIter)* | 1,425.06 ns | 272.90 ns | 1,496.91 ns | — | **113.91 ns** |
| **64 KiB Blob write (`uninit+copy`)** | **2,381.35 ns** | 2,725.02 ns | 2,827.97 ns | 3,079.21 ns | — | — |
| **64 KiB Blob zero-copy read** | **15.60 ns** | 23.54 ns | 20.18 ns | 21.66 ns | — | — |
| **Wire size (64-key / 1,000-key obj)** | 3,723 B / 62,784 B | 3,723 B / 62,784 B | 1,725 B / 28,348 B | **1,589 B / 26,339 B** | — | 1,680 B / 28,507 B |

> **Notes:** Lite³ trades ~2.1–2.3x larger wire size and `O(log N)` B-tree array access for in-place mutability—yielding **165x–446x faster read-modify-write** than immutable binary formats (`VelocyPack`, `FlexBuffers`) and **39x–76x faster cold single-key extraction** than `simdjson` On-Demand and `yyjson`. For contiguous `O(1)` POD arrays on top of Lite³, see the companion `lite3-stl` (`l3std::vector_view`) library.

**To reproduce the comparison benchmark:**
```bash
cmake -S . -B build-compare \
  -DCMAKE_BUILD_TYPE=Release \
  -DLITE3CPP_DISABLE_OBSERVABILITY=ON \
  -DLITE3CPP_BUILD_COMPARE_BENCHMARK=ON
cmake --build build-compare --target lite3-cpp_compare_benchmark -j
./build-compare/lite3-cpp_compare_benchmark
```

## Observability Interface

The `lite3-cpp` library provides an extensible observability interface through `ILogger` and `IMetrics` to allow users to integrate their custom logging and metrics collection systems.

### `ILogger`

The `ILogger` interface allows you to plug in a custom logging backend. You can implement this interface and set your logger instance to receive detailed log messages from the library.

**Example Implementation (ConsoleLogger):**
```cpp
#include "observability.hpp"
#include <iostream>
#include <string_view>

class ConsoleLogger : public lite3cpp::ILogger {
public:
    bool log(lite3cpp::LogLevel level,
           std::string_view message,
           std::string_view operation,
           std::chrono::microseconds duration,
           size_t buffer_offset,
           std::string_view key) override {
        std::cout << "[LogLevel::" << static_cast<int>(level) << "] "
                  << message << " | "
                  << "operation: " << operation << " | "
                  << "duration: " << duration.count() << "us | "
                  << "offset: " << buffer_offset << " | "
                  << "key: " << key
                  << std::endl;
        return true;
    }
};
```

### `IMetrics`

The `IMetrics` interface provides hooks for collecting various performance and usage metrics from the library.

**Example Implementation (ConsoleMetrics):**
```cpp
#include "observability.hpp"
#include <iostream>
#include <string_view>

class ConsoleMetrics : public lite3cpp::IMetrics {
public:
    bool record_latency(std::string_view operation, double seconds) override { return true; }
    bool increment_operation_count(std::string_view operation, std::string_view status) override { return true; }
    bool set_buffer_usage(size_t used_bytes) override { return true; }
    bool set_buffer_capacity(size_t capacity_bytes) override { return true; }
    bool increment_node_splits() override { return true; }
    bool increment_hash_collisions() override { return true; }
};
```

### Metric Naming Conventions

To ensure consistency and facilitate easier analysis in external monitoring systems, it is recommended to follow a consistent naming convention for `operation` strings used in `IMetrics` methods (e.g., `record_latency`, `increment_operation_count`).

A suggested convention is `ComponentName.OperationName` or `ComponentName.Subsystem.OperationName`.

**Examples:**
*   `lite3-cpp.Buffer.SetString`
*   `lite3-cpp.Node.NodeWrite`
*   `lite3-cpp.Json.JsonParse`
*   `lite3-cpp.Iterator.IteratorNext`

### Setting Custom Implementations

You can set your custom `ILogger` and `IMetrics` implementations using the `lite3cpp::set_logger` and `lite3cpp::set_metrics` functions:

```cpp
#include "observability.hpp"
// Include your custom Logger and Metrics headers here

int main() {
    MyCustomLogger logger;
    MyCustomMetrics metrics;

    lite3cpp::set_logger(&logger);
    lite3cpp::set_metrics(&metrics);

    // ... Your lite3cpp library usage here ...

    // To reset to default null implementations (no-op), you can pass nullptr
    lite3cpp::set_logger(nullptr);
    lite3cpp::set_metrics(nullptr);

    return 0;
}
```

### Ownership Semantics

It is crucial to understand that the `lite3-cpp` library does **NOT** take ownership of the `ILogger` and `IMetrics` objects passed to `lite3cpp::set_logger` and `lite3cpp::set_metrics`. The caller is entirely responsible for managing the lifetime of these objects. Ensure that the logger and metrics instances remain valid and alive for as long as they are set and used by the `lite3-cpp` library to avoid use-after-free bugs.

### Thread Safety

The `lite3cpp::set_logger` and `lite3cpp::set_metrics` functions are thread-safe, allowing for concurrent updates to the global logger and metrics instances.

### Log Level Filtering

The `lite3-cpp` library allows you to control the verbosity of log messages through a global log level threshold. Messages with a `lite3cpp::LogLevel` lower than the set threshold will be filtered out and not passed to the `ILogger` implementation.

You can set the global log level threshold using `lite3cpp::set_log_level_threshold`:

```cpp
#include "observability.hpp"

int main() {
    // Set a logger and metrics collector first (as shown above)
    // ConsoleLogger logger;
    // lite3cpp::set_logger(&logger);

    // Set the log level threshold to Warning.
    // Only messages with lite3cpp::LogLevel::Warn or lite3cpp::LogLevel::Error will be processed.
    lite3cpp::set_log_level_threshold(lite3cpp::LogLevel::Warn);

    // ... library operations that generate logs ...

    // Reset to default (lite3cpp::LogLevel::Info)
    lite3cpp::set_log_level_threshold(lite3cpp::LogLevel::Info);

    return 0;
}
```

The internal logging calls within the `lite3-cpp` library use a helper function, `lite3cpp::log_if_enabled`, which automatically checks the global log level threshold before dispatching to your custom `ILogger` implementation. You can also use this helper function in your own code to ensure consistency with the `lite3-cpp` library's filtering logic.

### Error Handling in Implementations

The `log` method in `ILogger` and all methods in `IMetrics` now return a `bool` value. This return value indicates whether the observability operation (e.g., logging a message, recording a metric) was successfully *processed by the underlying implementation*.

*   **`true`**: The operation was successfully processed by the implementation.
*   **`false`**: The operation failed within the implementation (e.g., failed to write to a log file, failed to send metrics over a network).

The `lite3-cpp` library's core logic will generally *ignore* the return value from these methods to ensure that observability failures do not disrupt the primary application flow. However, implementers of `ILogger` and `IMetrics` can use this return value internally to handle their own errors (e.g., retries, fallback mechanisms, internal error logging).
