# Eclipse Cyclone DDS Router

DDS router for [Eclipse Cyclone DDS](https://github.com/eclipse-cyclonedds/cyclonedds): it
forwards data between DDS domains and can change topic names, partitions, QoS and content on
the way.

**Status:** early development, it does not route any data yet. The design is described in
[docs/design](docs/design/architecture.md) (in German).

## Building

The router requires CMake 3.16, a C99 compiler and an installed Cyclone DDS 11.1:

```bash
git clone --branch 11.1.0 https://github.com/eclipse-cyclonedds/cyclonedds.git
cmake -S cyclonedds -B cyclonedds/build -DCMAKE_INSTALL_PREFIX=<install-location>
cmake --build cyclonedds/build --target install
```

```bash
cmake -S . -B build -DCMAKE_PREFIX_PATH=<install-location> -DBUILD_TESTING=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

Options:

* `-DBUILD_TESTING=ON`: build the tests
* `-DWERROR=ON`: treat compiler warnings as errors
* `-DSANITIZER=address,undefined`: enable sanitizers. The thread sanitizer requires a Cyclone DDS
  built with it as well, and `TSAN_OPTIONS=suppressions=<path-to>/tests/tsan.supp`

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md). Commits must have a `Signed-off-by` line.

## License

EPL-2.0 OR BSD-3-Clause, see [LICENSE](LICENSE).
