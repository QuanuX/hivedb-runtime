<div align="center">
  <a href="https://quanux.org/HiveDB"><img src="assets/hivedb-hero-terminal.svg" width="100%" alt="QuanuX HiveDB · Read runtime · Swap a query provider on a verified snapshot."></a>
  <img src="assets/hivedb-pillars-matrix.svg" width="100%" alt="Before · Native as-of · Acquire a read lease → Switch · Indexed as-of · Match the active generation → After · Two leases · Finish the original query">
  <img src="assets/hivedb-formal-specs.svg" width="100%" alt="HiveDBRuntime · HiveDB::runtime · CMake 3.31+   /   POSIX">
</div>

<div align="center">

# QuanuX HiveDB · Read runtime

**Can an investigation continue across an index change?**

[Worked example](#worked-example) · [Install](#rolling-install) · [Build from source](#build-from-source) · [HiveDB core](https://github.com/QuanuX/HiveDB) · [Downloads](https://quanux.org/HiveDB#install)

</div>

A long analysis can hold its original provider while the next query uses a new index. Leases keep the provider alive, and the generation check lets the operator detect a competing update.

## Worked example

Assume `snapshot` is a verified tick snapshot and `absolute_path` identifies a trusted indexed module. The native lease remains valid across activation and reset.

```cpp
hivedb::plugins::Runtime runtime(snapshot);
auto before = runtime.acquire(HIVEDB_AS_OF_V1);
auto generation = runtime.activate(
    HIVEDB_AS_OF_V1, absolute_path, before.info().generation);
auto indexed = runtime.acquire(HIVEDB_AS_OF_V1);
runtime.reset(HIVEDB_AS_OF_V1, generation);
```

[Runtime and leases](plugins/include/hivedb/runtime.hpp) · [Research tools](RESEARCH.md) · [Analogue search](ANALOGUES.md)

Use generation zero only to add an absent capability. Reset restores the built-in as-of provider or removes a plugin-only capability. Native modules execute inside the caller. Admit only trusted files and explicit paths.

## Choosing trusted modules

When building the current research tools, install native modules alongside the runtime or in the corresponding sibling plugin prefix. To admit a custom directory at build time, pass `-DHIVEDB_RESEARCH_MODULE_DIR=/absolute/trusted/directory` to CMake. The tools resolve the installed provider for each capability. The metadata flag `--prefix` cannot authorize executable code.

On POSIX, keep the module and its directories under the current account or root, without group or world write permission. Install regular files with a single hard link. Avoid symlinks and parent traversal. For replay, the runtime compares the recorded digest with the selected module before running its initializer. The embedding C++ host remains responsible for choosing trusted modules and their dependencies.

## Rolling install

This selection builds **HiveDBRuntime 0.2.0** in the HiveDB rolling distribution. The RC4 bundle pairs the 0.2.0 extensions with the 0.1.0 native SDK. On Linux or macOS, provide CMake 3.31+, a C++26 toolchain and the [prerequisites below](#build-from-source).

```sh
conda create -n hivedb --override-channels -c QuanuX/label/rolling hivedb
conda activate hivedb
hive-plugins install --plugin runtime
export PATH="$CONDA_PREFIX/opt/hivedb/0.2.0rc4/bin:$PATH"
```

The installer includes HiveDB dependencies. Supply external development libraries separately. Use the paths printed by the installer if your prefix or release changes. To select this frozen beta in a fresh environment, use `-c QuanuX/label/beta hivedb=0.2.0rc4` in place of the rolling channel and package above.

## Build from source

This component requires HiveDB 0.1.0 EXACT CONFIG, HiveDBPluginApi 0.2.0 EXACT CONFIG, Threads. Use `prerequisites` for the installed prefixes separated by semicolons and `prefix` for a new installation directory.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_PREFIX_PATH="$prerequisites"
cmake --build build --parallel
cmake --install build
```

Import the installed target in a project with an existing `review` executable.

```cmake
find_package(HiveDBRuntime 0.2.0 EXACT CONFIG REQUIRED)
target_link_libraries(review PRIVATE HiveDB::runtime)
```

Keep this prefix separate from earlier combined HiveDBPlugins installations. Use a consistent core mode and compatible toolchain across linked packages.

## Ownership and license

**Copyright © 2026 QuanuX.** QuanuX develops and maintains HiveDB and does not accept outside contributions.

QuanuX licenses this component under the [GNU Affero General Public License, version 3 only](LICENSE) (`AGPL-3.0-only`). See [NOTICE](NOTICE) for attribution.
