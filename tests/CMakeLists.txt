#
# Copyright(c) 2026 Contributors to the Eclipse Foundation
#
# This program and the accompanying materials are made available under the
# terms of the Eclipse Public License v. 2.0 which is available at
# http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
# v. 1.0 which is available at
# http://www.eclipse.org/org/documents/edl-v10.php.
#
# SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause
#
include(CUnit)
include(CheckLanguage)

idlc_generate(TARGET test_types FILES idl/TestTypes.idl)
idlc_generate(TARGET test_fleet_types FILES "${PROJECT_SOURCE_DIR}/examples/aggregate_c/Fleet.idl")
idlc_generate(TARGET test_types_no_type_info FILES idl/TestTypesNoTypeInfo.idl NO_TYPE_INFO)

add_library(test_common STATIC common/test_common.c common/test_common.h)
target_include_directories(test_common PUBLIC "${CMAKE_CURRENT_LIST_DIR}/common")
target_link_libraries(test_common PUBLIC
  ucunit test_types test_types_no_type_info CycloneDDS::ddsc)

add_cunit_executable(cunit_router
  config.c
  edge.c
  events.c
  harness.c
  reader_cache.c
  router.c
  sertype.c
  type.c)
target_link_libraries(cunit_router PRIVATE test_common router_objects)

# Uses the shared library, for the plugins to use the same one
cyclonedds_router_add_plugin(test_plugin SOURCES plugins/test_plugin.c LINK test_types test_types_no_type_info)
add_cunit_executable(cunit_plugin plugin.c)
target_link_libraries(cunit_plugin PRIVATE test_common test_fleet_types router)
add_dependencies(cunit_plugin router_fleet_summary router_size_limit router_std_processors router_std_transforms router_test_plugin)
# These load the same library repeatedly. On macOS the address sanitizer doesn't notice that a library is
# unloaded and then reports its global variables as duplicates.
if(APPLE)
  set_tests_properties(
    router_plugin_errors router_plugin_needs_type router_plugin_processor router_plugin_latest router_plugin_aggregate PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_odr_violation=0")
endif()

add_test(NAME tool_version COMMAND cyclonedds-router --version)
set_tests_properties(tool_version PROPERTIES
  PASS_REGULAR_EXPRESSION "cyclonedds-router ${PROJECT_VERSION}")

file(GLOB example_configs "${PROJECT_SOURCE_DIR}/examples/config/*.xml")
find_program(XMLLINT xmllint)
foreach(config ${example_configs})
  get_filename_component(name "${config}" NAME_WE)
  add_test(NAME example_${name} COMMAND cyclonedds-router --check -c "${config}")
  if(XMLLINT)
    add_test(NAME example_${name}_schema COMMAND
      ${XMLLINT} --noout --schema "${PROJECT_SOURCE_DIR}/etc/cyclonedds-router.xsd" "${config}")
  endif()
endforeach()

# The public headers must be usable from C++, compiling is the test
check_language(CXX)
if(CMAKE_CXX_COMPILER)
  enable_language(CXX)
  add_library(test_headers_cxx OBJECT headers.cpp)
  target_link_libraries(test_headers_cxx PRIVATE router)
endif()

# Not a test: it is to be run manually on an otherwise idle system, using an optimized build
if(UNIX)
  add_executable(router_benchmark benchmark.c)
  target_link_libraries(router_benchmark PRIVATE test_types router_objects)
endif()
