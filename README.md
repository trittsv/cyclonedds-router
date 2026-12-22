# Eclipse Cyclone DDS Router

DDS router for [Eclipse Cyclone DDS](https://github.com/eclipse-cyclonedds/cyclonedds): it
forwards data between DDS domains and can change topic names, partitions, QoS and content on
the way.

**Status:** early development. It forwards topics between domains without needing their types
and can change topic names, partitions and QoS. The interface for plugins exists but isn't stable
yet. The design is described in
[docs/design](docs/design/architecture.md) (in German).

## Usage

```bash
cyclonedds-router -c examples/config/two-domains.xml
```

```xml
<CycloneDDSRouter xmlns="https://cdds.io/router/config">
  <Domains>
    <Domain name="d3" id="3"/>
    <Domain name="d4" id="4"/>
    <Domain name="d5" id="5" config="file://cyclonedds-d5.xml"/>
  </Domains>
  <Routes>
    <Route name="sensors" from="d3" to="d4,d5">
      <Include topic="rt/sensor/*"/>
      <Exclude topic="rt/sensor/debug*"/>
    </Route>
    <Mesh name="status" domains="d3,d4,d5">
      <Include topic="status"/>
    </Mesh>
  </Routes>
</CycloneDDSRouter>
```

* The configuration is only given by `-c`, which can be repeated to combine several files. The
  router does not use `CYCLONEDDS_URI`: Cyclone DDS is configured for each domain, by a file
  (`config`) or an embedded `<CycloneDDS>` element.
* `--check` checks the configuration, `--verbose` reports which topics are forwarded.
* Data forwarded into a domain is not forwarded from there to another one, that requires a route
  from where it originates.
* A topic that matches multiple routes between the same domains is forwarded by each of them.
* If the router can't keep up it discards data once the queue of a topic is full (`queue`,
  `overflow`), also if it is reliable.

Elements other than `Include` and `Exclude` in a route are components that process the data in the
order in which they are specified. They come from plugins, `std_transforms` is part of the router:

```xml
<Plugins><Plugin type="std_transforms"/></Plugins>
...
<Route name="uplink" from="robot1,robot2" to="control">
  <TopicRename match="rt/*" replace="${source.name}/\1"/>
  <Partition><Map from="" to="default"/><Prefix>${source.name}/</Prefix></Partition>
  <Qos><Reliability kind="best_effort"/></Qos>
</Route>
```

All elements are described in [etc/cyclonedds-router.xsd](etc/cyclonedds-router.xsd), see
[examples/config](examples/config) for examples.

## Plugins

Plugins are shared libraries with a C interface, [dds/router/plugin.h](src/core/include/dds/router/plugin.h),
that the router loads at run time, so there is no need to build the router itself. They can drop or
change samples (in serialized form) and change the topic and QoS of writers.
[examples/plugin_c](examples/plugin_c) is a complete example:

```bash
cmake -S examples/plugin_c -B plugin-build -DCMAKE_PREFIX_PATH=<install-location>
cmake --build plugin-build
```

`<Plugin type="size_limit"/>` loads it if the library is in the search path or next to the library of
the router, else its path has to be specified as `library`.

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
