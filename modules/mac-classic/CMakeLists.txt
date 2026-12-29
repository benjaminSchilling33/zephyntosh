# SPDX-License-Identifier: Apache-2.0
# Zephyr module: Apple compact Macintosh (SE / Classic) support.

# Tests only: the fake <mac/via.h> backed by the emulated VIA must come
# before the real board header (include order = order of these calls).
if(CONFIG_ADB_VIA_EMUL)
  zephyr_include_directories(emul/include)
endif()
zephyr_include_directories(include)

add_subdirectory(drivers)
add_subdirectory(subsys/shell)
add_subdirectory(subsys/banner)
add_subdirectory(subsys/netcfg)
add_subdirectory(subsys/ota)
add_subdirectory(subsys/games/pong)
add_subdirectory(subsys/games/snake)
add_subdirectory(subsys/games/blocks)
add_subdirectory(subsys/demo)
add_subdirectory(subsys/web)
add_subdirectory(subsys/maccon)
add_subdirectory(lib/floppy)
