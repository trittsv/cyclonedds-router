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
# Unmodified copy of the unit test framework of Cyclone DDS, which does not install it
include(GenerateExportHeader)

add_library(ucunit STATIC src/ucunit.c)
target_include_directories(ucunit
  PUBLIC
    "${CMAKE_CURRENT_LIST_DIR}/include"
    "${CMAKE_CURRENT_BINARY_DIR}/include")
generate_export_header(ucunit BASE_NAME UCUNIT EXPORT_FILE_NAME include/ucunit/export.h)
