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
project(router_http_example LANGUAGES C)

if(NOT TARGET CycloneDDS-Router::router)
  find_package(CycloneDDS-Router REQUIRED)
endif()

find_package(CURL REQUIRED)

idlc_generate(TARGET station_types FILES Station.idl)
cyclonedds_router_add_plugin(http SOURCES http.c LINK station_types CURL::libcurl)
