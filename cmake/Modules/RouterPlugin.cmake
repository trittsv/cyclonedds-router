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

# Builds a plugin for the router:
#
#   cyclonedds_router_add_plugin(<type> SOURCES <files> [LINK <libraries>])
#
# The target and the library are named router_<type>, which is where the router looks for it because
# of <Plugin type="<type>"/>. The sources must define the function <type>_create_router_plugin.
function(cyclonedds_router_add_plugin type)
  cmake_parse_arguments(PLUGIN "" "" "SOURCES;LINK" ${ARGN})
  if(NOT PLUGIN_SOURCES OR PLUGIN_UNPARSED_ARGUMENTS)
    message(FATAL_ERROR "usage: cyclonedds_router_add_plugin(<type> SOURCES <files> [LINK <libraries>])")
  endif()
  add_library(router_${type} SHARED ${PLUGIN_SOURCES})
  target_link_libraries(router_${type} PRIVATE CycloneDDS-Router::router ${PLUGIN_LINK})
  set_target_properties(router_${type} PROPERTIES C_VISIBILITY_PRESET hidden CXX_VISIBILITY_PRESET hidden)
endfunction()
