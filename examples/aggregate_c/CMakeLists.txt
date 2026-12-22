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
project(router_aggregate_example LANGUAGES C)

if(NOT TARGET CycloneDDS-Router::router)
  find_package(CycloneDDS-Router REQUIRED)
endif()

idlc_generate(TARGET fleet_types FILES Fleet.idl)
cyclonedds_router_add_plugin(fleet_summary SOURCES fleet_summary.c LINK fleet_types)
