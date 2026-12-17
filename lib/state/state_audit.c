/**
 * @file state_audit.c
 * @brief Audit log of state machine transitions and events.
 *
 * Producers (the state machine) call sm_audit_transition / sm_audit_event
 * from the SM hot path.  Each call updates the in-RAM ring (for the shell)
 * and hands the entry to the data logger, which stores it in the flight
 * log next to the measurements (see data_logger_sm_audit()).  Neither
 * blocks, so no flight-critical task ever waits on storage here.
 *
 * Copyright (c) 2025-2026 Auxspace e.V.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <aurora/lib/state/audit.h>

#if defined(CONFIG_DATA_LOGGER)
#include <aurora/lib/data_logger.h>
#endif /* CONFIG_DATA_LOGGER */

LOG_MODULE_REGISTER(state_audit, CONFIG_STATE_MACHINE_LOG_LEVEL);

#define AUDIT_SIZE CONFIG_AURORA_STATE_MACHINE_AUDIT_LOG_SIZE

/* Ring buffer state (queryable from the shell). All access is serialised
 * by ring_mutex — producers (sm_audit_transition / sm_audit_event) and
 * shell readers (sm_audit_get / count / clear) all hold it briefly. The
 * critical section never makes blocking calls, so the SM thread can take
 * it without back-pressure from the FS.
 */
static struct sm_audit_entry ring[AUDIT_SIZE];
static uint32_t head;
static uint32_t count;
static K_MUTEX_DEFINE(ring_mutex);

static void ring_push(const struct sm_audit_entry *e)
{
	k_mutex_lock(&ring_mutex, K_FOREVER);
	ring[head] = *e;
	head = (head + 1) % AUDIT_SIZE;
	if (count < AUDIT_SIZE) {
		count++;
	}
	k_mutex_unlock(&ring_mutex);
}

static void log_entry(const struct sm_audit_entry *e)
{
	if (e->type == SM_AUDIT_TRANSITION) {
		LOG_INF("transition %s -> %s", sm_state_str(e->from),
			sm_state_str(e->to));
	} else {
		LOG_INF("event in %s: %s", sm_state_str(e->from),
			sm_event_str(e->event));
	}
}

static void publish(const struct sm_audit_entry *e)
{
	ring_push(e);
	log_entry(e);

#if defined(CONFIG_DATA_LOGGER)
	const struct dl_sm_audit dl = {
		.kind = (e->type == SM_AUDIT_TRANSITION)
			? DL_SM_AUDIT_TRANSITION : DL_SM_AUDIT_EVENT,
		.from = (uint8_t)e->from,
		.to = (uint8_t)e->to,
		.event = (e->type == SM_AUDIT_EVENT) ? (uint16_t)e->event : 0,
	};

	data_logger_sm_audit(e->timestamp_ns, &dl);
#endif /* CONFIG_DATA_LOGGER */
}

void sm_audit_transition(enum sm_state from, enum sm_state to)
{
	struct sm_audit_entry e = {
		.timestamp_ns = k_ticks_to_ns_floor64(k_uptime_ticks()),
		.type = SM_AUDIT_TRANSITION,
		.from = from,
		.to = to,
		.event = SM_EV_COUNT,
	};

	publish(&e);
}

void sm_audit_event(enum sm_state state, enum sm_event_id event)
{
	struct sm_audit_entry e = {
		.timestamp_ns = k_ticks_to_ns_floor64(k_uptime_ticks()),
		.type = SM_AUDIT_EVENT,
		.from = state,
		.to = state,
		.event = event,
	};

	publish(&e);
}

uint32_t sm_audit_count(void)
{
	uint32_t c;

	k_mutex_lock(&ring_mutex, K_FOREVER);
	c = count;
	k_mutex_unlock(&ring_mutex);

	return c;
}

int sm_audit_get(uint32_t idx, struct sm_audit_entry *entry)
{
	uint32_t pos;

	if (entry == NULL) {
		return -EINVAL;
	}

	k_mutex_lock(&ring_mutex, K_FOREVER);

	if (idx >= count) {
		k_mutex_unlock(&ring_mutex);
		return -EINVAL;
	}

	/* oldest entry is at (head - count) mod AUDIT_SIZE */
	pos = (head + AUDIT_SIZE - count + idx) % AUDIT_SIZE;
	*entry = ring[pos];

	k_mutex_unlock(&ring_mutex);

	return 0;
}

void sm_audit_clear(void)
{
	k_mutex_lock(&ring_mutex, K_FOREVER);
	head = 0;
	count = 0;
	k_mutex_unlock(&ring_mutex);
}
