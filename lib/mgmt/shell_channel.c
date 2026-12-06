/**
 * @file shell_channel.c
 * @brief Build-time check that SMP over the shell has the UART to itself.
 *
 * The SMP shell transport writes its frames straight to the shell UART.
 * The UART log backend writes to its own UART from the log thread, byte by
 * byte, so if both are the same device a log line lands in the middle of an
 * SMP response and the client drops it as corrupt.  There is no runtime fix
 * that is safe (pausing the backend also swallows the fatal-error output of
 * a crash), so the boards keep logs on a separate UART and this file makes
 * a configuration that puts them back on the shell UART fail to build.
 *
 * Copyright (c) 2026 Auxspace e.V.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/devicetree.h>
#include <zephyr/toolchain.h>

#if defined(CONFIG_LOG_BACKEND_UART) && DT_HAS_CHOSEN(zephyr_shell_uart)

#define SHELL_UART DT_CHOSEN(zephyr_shell_uart)

#if DT_HAS_CHOSEN(zephyr_log_uart)
/* The backend writes to every UART listed in zephyr,log-uart. */
#define LOG_UART_IS_SHELL(node_id, prop, idx) \
	DT_SAME_NODE(DT_PHANDLE_BY_IDX(node_id, prop, idx), SHELL_UART)
#define LOGS_ON_SHELL_UART \
	(DT_FOREACH_PROP_ELEM_SEP(DT_CHOSEN(zephyr_log_uart), uarts, \
				  LOG_UART_IS_SHELL, (||)))
#else
/* Without zephyr,log-uart the backend writes to the console. */
#define LOGS_ON_SHELL_UART DT_SAME_NODE(DT_CHOSEN(zephyr_console), SHELL_UART)
#endif

BUILD_ASSERT(!LOGS_ON_SHELL_UART,
	     "The UART log backend writes to the shell UART, which carries "
	     "MCUmgr SMP frames: log output would corrupt them. Point "
	     "zephyr,console (or zephyr,log-uart) at another UART, or set "
	     "CONFIG_LOG_BACKEND_UART=n.");

#endif /* CONFIG_LOG_BACKEND_UART && zephyr,shell-uart */
