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
cmake_minimum_required(VERSION 3.16)
# Always the version of the Cyclone DDS it is for
project(CycloneDDS-Router VERSION 11.1.0 LANGUAGES C)

set(default_build_type "RelWithDebInfo")
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  message(STATUS "Setting build type to '${default_build_type}' as none was specified.")
  set(CMAKE_BUILD_TYPE "${default_build_type}" CACHE
      STRING "Choose the type of build." FORCE)
  set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS
    "Debug" "Release" "MinSizeRel" "RelWithDebInfo")
endif()

# Plugins resolve the router API against the core library, so it has to be shared
option(BUILD_SHARED_LIBS "Build using shared libraries" ON)
if(NOT BUILD_SHARED_LIBS)
  message(FATAL_ERROR "The router loads plugins that link against its core library and requires BUILD_SHARED_LIBS=ON")
endif()
option(BUILD_TESTING "Build the testing tree." OFF)
option(WERROR "Treat compiler warnings as errors" OFF)
set(SANITIZER "" CACHE STRING "Sanitizers to enable on the build.")

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/cmake/Modules")

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED TRUE)

# The router uses interfaces of Cyclone DDS that are installed but not covered by its
# compatibility promise (the reader history cache and sertype/serdata), which is why it
# requires the same minor version.
set(CYCLONEDDS_REQUIRED_VERSION "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}")
find_package(CycloneDDS ${CYCLONEDDS_REQUIRED_VERSION} REQUIRED)
if(NOT CycloneDDS_VERSION MATCHES "^${PROJECT_VERSION_MAJOR}\\.${PROJECT_VERSION_MINOR}\\.")
  message(FATAL_ERROR "Cyclone DDS ${CYCLONEDDS_REQUIRED_VERSION}.x is required, found ${CycloneDDS_VERSION}")
endif()

if(CMAKE_C_COMPILER_ID MATCHES "Clang")
  add_compile_options(-Wall -Wextra -Wconversion -Wunused -Winfinite-recursion
    -Wassign-enum -Wcomma -Wdocumentation -Wconditional-uninitialized -Wshadow
    $<$<COMPILE_LANGUAGE:C>:-Wstrict-prototypes> $<$<COMPILE_LANGUAGE:C>:-Wmissing-prototypes>)
elseif(CMAKE_C_COMPILER_ID STREQUAL "GNU")
  add_compile_options(-Wall -Wextra -Wconversion $<$<COMPILE_LANGUAGE:C>:-Wmissing-prototypes>)
elseif(MSVC)
  add_compile_options(/W3)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
endif()
if(WERROR)
  add_compile_options($<IF:$<C_COMPILER_ID:MSVC>,/WX,-Werror>)
endif()

if(SANITIZER)
  string(REGEX REPLACE "[ ,;]+" ";" SANITIZER "${SANITIZER}")
  foreach(san ${SANITIZER})
    if(NOT san STREQUAL "none")
      message(STATUS "Enabling sanitizer: ${san}")
      add_compile_options(-fno-omit-frame-pointer "-fsanitize=${san}")
      add_link_options("-fsanitize=${san}")
    endif()
  endforeach()
endif()

# Build all executables and libraries into the top-level /bin and /lib folders.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/lib")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/lib")

include(CMakePackageConfigHelpers)
include(GNUInstallDirs)
include(RouterPlugin)

# Installations are relocatable: people download a prebuilt router and unpack it anywhere. The
# link path is for finding a Cyclone DDS that is installed elsewhere, packages include it.
if(NOT DEFINED CMAKE_INSTALL_RPATH_USE_LINK_PATH)
  set(CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)
endif()
file(RELATIVE_PATH libdir_from_bindir
  "${CMAKE_INSTALL_FULL_BINDIR}" "${CMAKE_INSTALL_FULL_LIBDIR}")
if(APPLE)
  set(CMAKE_INSTALL_RPATH "@loader_path/${libdir_from_bindir}" "@loader_path")
elseif(UNIX)
  set(CMAKE_INSTALL_RPATH "$ORIGIN/${libdir_from_bindir}" "$ORIGIN")
endif()

if(BUILD_TESTING)
  enable_testing()
endif()

add_subdirectory(src)
if(BUILD_TESTING)
  add_subdirectory(examples/aggregate_c)
  add_subdirectory(examples/plugin_c)
  find_package(CURL)
  if(CURL_FOUND)
    add_subdirectory(examples/http_c)
  else()
    message(STATUS "libcurl not found, not building examples/http_c and its tests")
  endif()
  add_subdirectory(tests)
endif()

install(
  FILES etc/cyclonedds-router.xsd
  DESTINATION "${CMAKE_INSTALL_DATADIR}/cyclonedds-router" COMPONENT bin)
install(
  DIRECTORY examples
  DESTINATION "${CMAKE_INSTALL_DATADIR}/cyclonedds-router" COMPONENT bin)
install(
  FILES LICENSE NOTICE.md README.md CHANGELOG.md
  DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/cyclonedds-router" COMPONENT bin)

set(CMAKE_INSTALL_CMAKEDIR "${CMAKE_INSTALL_LIBDIR}/cmake/${PROJECT_NAME}")
configure_package_config_file(
  "${CMAKE_CURRENT_LIST_DIR}/PackageConfig.cmake.in"
  "${PROJECT_NAME}Config.cmake"
  INSTALL_DESTINATION "${CMAKE_INSTALL_CMAKEDIR}")
write_basic_package_version_file(
  "${PROJECT_NAME}ConfigVersion.cmake"
  VERSION ${PROJECT_VERSION}
  COMPATIBILITY SameMajorVersion)
install(
  FILES
    "${CMAKE_CURRENT_BINARY_DIR}/${PROJECT_NAME}Config.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/${PROJECT_NAME}ConfigVersion.cmake"
    cmake/Modules/RouterPlugin.cmake
  DESTINATION "${CMAKE_INSTALL_CMAKEDIR}" COMPONENT dev)
install(
  EXPORT "${PROJECT_NAME}"
  FILE "${PROJECT_NAME}Targets.cmake"
  NAMESPACE "${PROJECT_NAME}::"
  DESTINATION "${CMAKE_INSTALL_CMAKEDIR}" COMPONENT dev)

# The archives for download, scripts/package.sh adds Cyclone DDS to these
if(MSVC)
  set(CMAKE_INSTALL_SYSTEM_RUNTIME_COMPONENT lib)
  include(InstallRequiredSystemLibraries)
endif()
if(APPLE)
  set(package_system "macos")
else()
  string(TOLOWER "${CMAKE_SYSTEM_NAME}" package_system)
endif()
string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" package_processor)
string(REPLACE "amd64" "x86_64" package_processor "${package_processor}")
if(WIN32)
  set(CPACK_GENERATOR "ZIP")
else()
  set(CPACK_GENERATOR "TGZ")
endif()
set(CPACK_PACKAGE_NAME "cyclonedds-router")
set(CPACK_PACKAGE_VENDOR "Eclipse Cyclone DDS project")
set(CPACK_PACKAGE_FILE_NAME "cyclonedds-router-${PROJECT_VERSION}-${package_system}-${package_processor}")
set(CPACK_VERBATIM_VARIABLES TRUE)
include(CPack)
