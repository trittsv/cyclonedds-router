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
include(GenerateExportHeader)

# The internal functions are not exported from the library, the tests link the objects instead
add_library(router_objects OBJECT
  src/bridge.c
  src/config.c
  src/edge.c
  src/idl.c
  src/params.c
  src/pipeline.c
  src/processor.c
  src/reader_cache.c
  src/registry.c
  src/router.c
  src/sample.c
  src/sertype.c
  src/type.c
  src/writer.c)
set_target_properties(router_objects PROPERTIES
  POSITION_INDEPENDENT_CODE TRUE
  C_VISIBILITY_PRESET hidden)
target_compile_definitions(router_objects PRIVATE router_EXPORTS)

add_library(router $<TARGET_OBJECTS:router_objects>)
add_library(${PROJECT_NAME}::router ALIAS router)

configure_file(
  "${CMAKE_CURRENT_LIST_DIR}/include/dds/router/version.h.in"
  "${CMAKE_CURRENT_BINARY_DIR}/include/dds/router/version.h" @ONLY)
generate_export_header(
  router BASE_NAME DDS_ROUTER EXPORT_FILE_NAME include/dds/router/export.h)

target_include_directories(router_objects
  PUBLIC
    "${CMAKE_CURRENT_LIST_DIR}/include"
    "${CMAKE_CURRENT_BINARY_DIR}/include"
    "${CMAKE_CURRENT_LIST_DIR}/src")
target_link_libraries(router_objects PUBLIC CycloneDDS::ddsc CycloneDDS::idl ${CMAKE_DL_LIBS})
target_include_directories(router
  PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_LIST_DIR}/include>"
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(router PUBLIC CycloneDDS::ddsc PRIVATE CycloneDDS::idl ${CMAKE_DL_LIBS})
set_target_properties(router PROPERTIES
  OUTPUT_NAME "cyclonedds-router"
  LINKER_LANGUAGE C
  VERSION ${PROJECT_VERSION}
  SOVERSION ${PROJECT_VERSION_MAJOR})
# For finding plugins next to the library, when installed CMAKE_INSTALL_RPATH takes care of it
if(APPLE)
  set_target_properties(router PROPERTIES BUILD_RPATH "@loader_path")
elseif(UNIX)
  set_target_properties(router PROPERTIES BUILD_RPATH "\$ORIGIN")
endif()
if(WIN32)
  # the executable has the same name, avoid both writing cyclonedds-router.pdb
  set_target_properties(router PROPERTIES PDB_NAME "cyclonedds-router-core")
endif()

install(
  TARGETS router
  EXPORT "${PROJECT_NAME}"
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT lib
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT lib
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT dev)
install(
  DIRECTORY
    "${CMAKE_CURRENT_LIST_DIR}/include/"
    "${CMAKE_CURRENT_BINARY_DIR}/include/"
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}" COMPONENT dev
  FILES_MATCHING PATTERN "*.h")
