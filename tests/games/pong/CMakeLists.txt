# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20.0)
# zpong game logic (modules/mac-classic/subsys/games/pong/pong_core.c,
# <mac/pong.h>) from the mac-classic module (repository root).
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(pong_core_tests)
target_sources(app PRIVATE src/test_pong.c)
