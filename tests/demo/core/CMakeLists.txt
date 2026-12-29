# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20.0)
# zdemo math (modules/mac-classic/subsys/demo/demo_core.c, <mac/demo.h>)
# from the mac-classic module (repository root).
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(demo_core_tests)
target_sources(app PRIVATE src/test_demo.c)
