# Eclipse Cyclone DDS Router

DDS router for [Eclipse Cyclone DDS](https://github.com/eclipse-cyclonedds/cyclonedds): it
forwards data between DDS domains and can change topic names, partitions, QoS and content on
the way.

**Status:** early development. It forwards topics between domains without needing their types
and can change topic names, partitions and QoS. The interface for plugins exists but isn't stable
yet. The design is described in
[docs/design](docs/design/architecture.md) (in German).

## Installation

There are archives for Linux (x86_64, aarch64), macOS (arm64) and Windows (x86_64) that contain everything
needed for running the router and for building plugins, including Cyclone DDS. Unpack it anywhere and run
`bin/cyclonedds-router`, the examples are in `share/cyclonedds-router/examples`.

* Linux: requires glibc 2.35 and OpenSSL 3, e.g. Ubuntu 22.04 or Debian 12
* macOS: the programs aren't signed by a registered developer. If macOS refuses to run these use
  `xattr -dr com.apple.quarantine <directory>`.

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

### Types

The router doesn't need to know the types of the data, except for:

* plugins that access the contents of the data
* transient-local topics that have a key, if the writer doesn't send key hashes

It then gets the type from the other participants. For those that don't provide type information
specify the IDL files, there is no need to compile these:

```xml
<Types>
  <Idl file="legacy.idl"/>
  <TypeMap topic="legacy/pose" type="legacy::Pose"/> <!-- only if the name of the type differs -->
</Types>
```

`#include` and include guards are supported. For files that need more of the preprocessor use the
output of `idlc -E`. Types without an extensibility annotation are final, as for `idlc`.

## Plugins

Plugins are shared libraries with a C interface, [dds/router/plugin.h](src/core/include/dds/router/plugin.h),
that the router loads at run time, so there is no need to build the router itself. Their components
can be:

* transforms, used in a route: these can drop or change samples and change the topic and QoS of writers
* processors, for combining data, creating new data or changing when it is sent. They have any number of
  inputs and outputs in any of the domains, and a timer. They can also connect the router to something
  other than DDS.

These plugins come with the router:

* `std_transforms`: `TopicRename`, `Partition`, `Qos`
* `std_processors`: `Latest`, which reduces the rate without losing the last value of an instance

Merging topics and splitting them by partition is possible with routes, see
[merge-split.xml](examples/config/merge-split.xml).

[examples/plugin_c](examples/plugin_c) is a complete example of a transform and
[examples/aggregate_c](examples/aggregate_c) of a processor, which summarizes data of several robots.
[examples/http_c](examples/http_c) sends samples to an HTTP server and writes those it gets from one,
which requires libcurl. These are built separately from the router:

```bash
cmake -S examples/plugin_c -B plugin-build -DCMAKE_PREFIX_PATH=<install-location>
cmake --build plugin-build
```

`<Plugin type="size_limit"/>` loads it if the library is in the search path or next to the library of
the router, else its path has to be specified as `library`.

A plugin that includes the code `idlc` generates for a type can access the data as a C struct:

```c
static dds_router_verdict_t on_sample (void *state, dds_router_sample_t *sample)
{
  const void *data;
  if (!(dds_router_sample_status (sample) & DDS_ROUTER_STATUS_DATA))
    return DDS_ROUTER_PASS;
  if (dds_router_sample_get (sample, &Fleet_Pose_desc, &data) != DDS_RETCODE_OK)
    return DDS_ROUTER_DROP; /* not this type, or invalid data */
  Fleet_Pose pose = *(const Fleet_Pose *) data;
  pose.speed *= 3.6;
  return dds_router_sample_set (sample, &Fleet_Pose_desc, &pose) == DDS_RETCODE_OK ? DDS_ROUTER_PASS : DDS_ROUTER_DROP;
}
```

If a plugin works for any type it can have the router get the type from the other participants
(`DDS_ROUTER_NEEDS_TYPE`). For participants that don't provide type information, the types can
come from an IDL file, or a plugin can register them (`dds_router_register_type`).

## Building

The router requires CMake 3.16, a C99 compiler and an installed Cyclone DDS. It always has the version
of the Cyclone DDS it is for: `master` is built with the `master` of Cyclone DDS, and a release with the
release of the same version, e.g. `git clone --branch 11.1.0` for both.

```bash
git clone https://github.com/eclipse-cyclonedds/cyclonedds.git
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

`scripts/package.sh` builds the archive for download and `scripts/test-package.sh` checks it. GitHub
Actions does this for all platforms. A tag has the same name as the one of Cyclone DDS that it is built
with, e.g. `11.1.0`, and also creates a draft of a release.

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md). Commits must have a `Signed-off-by` line.

## License

EPL-2.0 OR BSD-3-Clause, see [LICENSE](LICENSE).
