# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20.0)
# zsnake game logic (modules/mac-classic/subsys/games/snake/snake_core.c,
# <mac/snake.h>) from the mac-classic module (repository root).
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(snake_core_tests)
target_sources(app PRIVATE src/test_snake.c)
