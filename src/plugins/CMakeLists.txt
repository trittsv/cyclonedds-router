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
cyclonedds_router_add_plugin(std_processors SOURCES
  std_processors/latest.c
  std_processors/std_processors.c
  std_processors/std_processors.h)
cyclonedds_router_add_plugin(std_transforms SOURCES
  std_transforms/partition.c
  std_transforms/pattern.c
  std_transforms/qos.c
  std_transforms/std_transforms.c
  std_transforms/std_transforms.h
  std_transforms/topic_rename.c)
install(
  TARGETS router_std_processors router_std_transforms
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT lib
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT lib)
