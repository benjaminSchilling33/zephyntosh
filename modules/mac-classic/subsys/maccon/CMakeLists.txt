# SPDX-License-Identifier: Apache-2.0
# maccon: console client for the macterm telnet bridge.
# core/    portable library (no OS calls, unit-tested)
# runtime/ Zephyr runtime: main loop, connection, terminal/input backends
if(CONFIG_MACCON)
  set(MACCON_DIR ${CMAKE_CURRENT_LIST_DIR})
  zephyr_library_named(maccon)
  zephyr_library_sources(
    ${MACCON_DIR}/core/telnet.c
    ${MACCON_DIR}/core/sb.c
    ${MACCON_DIR}/core/lineedit.c
    ${MACCON_DIR}/core/vtkeys.c
    ${MACCON_DIR}/core/ui.c
  )
  zephyr_library_sources_ifdef(CONFIG_MACCON_APP ${MACCON_DIR}/runtime/maccon.c)
  zephyr_library_sources_ifdef(CONFIG_MACCON_TERM_UART ${MACCON_DIR}/runtime/term_uart.c)
  zephyr_library_sources_ifdef(CONFIG_MACCON_TERM_MACTEXT ${MACCON_DIR}/runtime/term_mactext.c)
  zephyr_library_sources_ifdef(CONFIG_MACCON_INPUT_UART ${MACCON_DIR}/runtime/input_uart.c)
  zephyr_library_sources_ifdef(CONFIG_MACCON_INPUT_KBD ${MACCON_DIR}/runtime/input_kbd.c)
  zephyr_library_sources_ifdef(CONFIG_MACCON_SHELL ${MACCON_DIR}/runtime/shell_maccon.c)
  if(CONFIG_MACCON_APP AND CONFIG_ARCH_POSIX)
    zephyr_library_sources(${MACCON_DIR}/runtime/native_args.c)
    zephyr_library_include_directories(${ZEPHYR_BASE}/boards/native/native_sim)
    if(CONFIG_UART_NATIVE_PTY_0_ON_STDINOUT)
      target_sources(native_simulator INTERFACE ${MACCON_DIR}/runtime/native_tty_raw.c)
    endif()
  endif()
endif()
