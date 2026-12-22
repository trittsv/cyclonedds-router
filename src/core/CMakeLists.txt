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

add_library(router src/router.c)
add_library(${PROJECT_NAME}::router ALIAS router)

configure_file(
  "${CMAKE_CURRENT_LIST_DIR}/include/dds/router/version.h.in"
  "${CMAKE_CURRENT_BINARY_DIR}/include/dds/router/version.h" @ONLY)
generate_export_header(
  router BASE_NAME DDS_ROUTER EXPORT_FILE_NAME include/dds/router/export.h)

target_include_directories(router
  PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_LIST_DIR}/include>"
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
  PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/src")
target_link_libraries(router PUBLIC CycloneDDS::ddsc)
set_target_properties(router PROPERTIES
  OUTPUT_NAME "cyclonedds-router"
  C_VISIBILITY_PRESET hidden
  VERSION ${PROJECT_VERSION}
  SOVERSION ${PROJECT_VERSION_MAJOR})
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
