/**
 * @file sm_audit.c
 * @brief State machine audit records in the data logger.
 *
 *  - log_enqueue() stamps datapoints with the state the last audit entry
 *    left, unless they carry their own.
 *  - The audit backlog keeps the newest entries when nobody drains it.
 *  - The CSV and InfluxDB formatters render states, transitions and events.
 *
 * The bin round trip lives with the other conversion tests in main.c.
 *
 * Copyright (c) 2026 Auxspace e.V.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>

#include <zephyr/fs/fs.h>
#include <zephyr/ztest.h>

#include <aurora/lib/data_logger.h>

/* -------------------------------------------------------------------------- */
/*  Names (override the data logger's weak defaults)                          */
/* -------------------------------------------------------------------------- */

#define ST_IDLE  0
#define ST_ARMED 1
#define ST_BOOST 2

#define EV_INIT  0
#define EV_COMMA 1

const char *data_logger_sm_state_name(uint8_t state)
{
	static const char *const names[] = {"IDLE", "ARMED", "BOOST"};

	return state < ARRAY_SIZE(names) ? names[state] : NULL;
}

const char *data_logger_sm_event_name(uint16_t event)
{
	switch (event) {
	case EV_INIT:
		return "state machine initialized";
	case EV_COMMA:
		return "orientation, altitude \"and\" timing";
	default:
		return NULL;
	}
}

/* -------------------------------------------------------------------------- */
/*  Queues                                                                    */
/* -------------------------------------------------------------------------- */

extern struct k_msgq log_msgq;
extern struct k_msgq sm_audit_msgq;

static void queues_before(void *fixture)
{
	ARG_UNUSED(fixture);
	k_msgq_purge(&log_msgq);
	k_msgq_purge(&sm_audit_msgq);
}

ZTEST_SUITE(data_logger_sm_audit, NULL, NULL, queues_before, NULL, NULL);

static void audit_transition(uint64_t ts, uint8_t from, uint8_t to)
{
	const struct dl_sm_audit a = {
		.kind = DL_SM_AUDIT_TRANSITION, .from = from, .to = to,
	};

	data_logger_sm_audit(ts, &a);
}

static void audit_event(uint64_t ts, uint8_t state, uint16_t event)
{
	const struct dl_sm_audit a = {
		.kind = DL_SM_AUDIT_EVENT, .from = state, .to = state,
		.event = event,
	};

	data_logger_sm_audit(ts, &a);
}

/**
 * @brief A datapoint is stamped with the state of the latest audit entry,
 *        and an entry is queued as an AURORA_DATA_SM_AUDIT datapoint.
 */
ZTEST(data_logger_sm_audit, test_enqueue_stamps_state)
{
	struct datapoint dp = {
		.timestamp_ns = 10,
		.type = AURORA_DATA_BARO,
		.channel_count = 2,
	};
	struct datapoint out;

	audit_transition(5, ST_IDLE, ST_ARMED);

	zassert_ok(k_msgq_get(&sm_audit_msgq, &out, K_NO_WAIT));
	zassert_equal(out.type, AURORA_DATA_SM_AUDIT);
	zassert_equal(out.timestamp_ns, 5);
	zassert_equal(out.sm_audit.kind, DL_SM_AUDIT_TRANSITION);
	zassert_equal(out.sm_audit.from, ST_IDLE);
	zassert_equal(out.sm_audit.to, ST_ARMED);
	zassert_true(out.flags & DP_FLAG_SM_STATE);
	zassert_equal(out.sm_state, ST_ARMED);

	log_enqueue(&dp);
	zassert_ok(k_msgq_get(&log_msgq, &out, K_NO_WAIT));
	zassert_true(out.flags & DP_FLAG_SM_STATE, "datapoint not stamped");
	zassert_equal(out.sm_state, ST_ARMED);

	/* One that already says where it was captured keeps that. */
	dp.flags = DP_FLAG_SM_STATE;
	dp.sm_state = ST_BOOST;
	log_enqueue(&dp);
	zassert_ok(k_msgq_get(&log_msgq, &out, K_NO_WAIT));
	zassert_equal(out.sm_state, ST_BOOST);
}

/**
 * @brief With no log draining it, the backlog keeps the newest entries,
 *        and the seq gap shows how many were dropped.
 */
ZTEST(data_logger_sm_audit, test_backlog_drops_oldest)
{
	const uint32_t depth = CONFIG_DATA_LOGGER_SM_AUDIT_BACKLOG;
	struct datapoint first;
	struct datapoint out;

	audit_event(1, ST_IDLE, EV_INIT);
	zassert_ok(k_msgq_peek(&sm_audit_msgq, &first));

	for (uint32_t i = 0; i < depth + 2; i++) {
		audit_event(2 + i, ST_IDLE, EV_INIT);
	}

	zassert_equal(k_msgq_num_used_get(&sm_audit_msgq), depth);
	zassert_ok(k_msgq_get(&sm_audit_msgq, &out, K_NO_WAIT));
	zassert_equal(out.sm_audit.seq, first.sm_audit.seq + 3,
		      "expected the 3 oldest entries to be dropped");
}

/* -------------------------------------------------------------------------- */
/*  Text formatters                                                           */
/* -------------------------------------------------------------------------- */

#if defined(CONFIG_DATA_LOGGER_CONVERT_CSV) || \
	defined(CONFIG_DATA_LOGGER_CONVERT_INFLUX)

static char text[2048];

static int read_all(const char *path)
{
	struct fs_file_t f;
	ssize_t n;

	fs_file_t_init(&f);
	if (fs_open(&f, path, FS_O_READ) != 0) {
		return -ENOENT;
	}
	n = fs_read(&f, text, sizeof(text) - 1);
	fs_close(&f);
	if (n < 0) {
		return (int)n;
	}
	text[n] = '\0';
	return (int)n;
}

static struct data_logger fmt_logger;

/* A short flight: arm, a baro sample, an event whose text needs quoting,
 * and boost together with an accel sample.  50 ms apart, so every step is
 * a row of its own in either CSV window config.
 */
static void write_flight(const struct data_logger_formatter *fmt)
{
	struct datapoint dp = {0};

	memset(&fmt_logger, 0, sizeof(fmt_logger));
	zassert_ok(data_logger_init(&fmt_logger, "smaudit", fmt));
	zassert_ok(data_logger_start(&fmt_logger));

	dp = (struct datapoint){
		.timestamp_ns = 1000,
		.type = AURORA_DATA_SM_AUDIT,
		.flags = DP_FLAG_SM_STATE,
		.sm_state = ST_ARMED,
		.sm_audit = {.kind = DL_SM_AUDIT_TRANSITION,
			     .from = ST_IDLE, .to = ST_ARMED, .seq = 4},
	};
	zassert_ok(data_logger_write(&fmt_logger, &dp));

	dp = (struct datapoint){
		.timestamp_ns = 50000000,
		.type = AURORA_DATA_BARO,
		.channel_count = 2,
		.flags = DP_FLAG_SM_STATE,
		.sm_state = ST_ARMED,
		.channels = {{25, 500000}, {101, 0}},
	};
	zassert_ok(data_logger_write(&fmt_logger, &dp));

	dp = (struct datapoint){
		.timestamp_ns = 100000000,
		.type = AURORA_DATA_SM_AUDIT,
		.flags = DP_FLAG_SM_STATE,
		.sm_state = ST_ARMED,
		.sm_audit = {.kind = DL_SM_AUDIT_EVENT, .from = ST_ARMED,
			     .to = ST_ARMED, .event = EV_COMMA, .seq = 5},
	};
	zassert_ok(data_logger_write(&fmt_logger, &dp));

	dp = (struct datapoint){
		.timestamp_ns = 150000000,
		.type = AURORA_DATA_SM_AUDIT,
		.flags = DP_FLAG_SM_STATE,
		.sm_state = ST_BOOST,
		.sm_audit = {.kind = DL_SM_AUDIT_TRANSITION,
			     .from = ST_ARMED, .to = ST_BOOST, .seq = 6},
	};
	zassert_ok(data_logger_write(&fmt_logger, &dp));

	dp = (struct datapoint){
		.timestamp_ns = 150000001,
		.type = AURORA_DATA_IMU_ACCEL,
		.channel_count = 3,
		.flags = DP_FLAG_SM_STATE,
		.sm_state = ST_BOOST,
		.channels = {{0, 0}, {0, 0}, {30, 0}},
	};
	zassert_ok(data_logger_write(&fmt_logger, &dp));

	/* No state on this one: the row shows the last known. */
	dp = (struct datapoint){
		.timestamp_ns = 200000000,
		.type = AURORA_DATA_VBAT,
		.channel_count = 1,
		.channels = {{7, 0}},
	};
	zassert_ok(data_logger_write(&fmt_logger, &dp));
}

#endif /* CONVERT_CSV || CONVERT_INFLUX */

#if defined(CONFIG_DATA_LOGGER_CONVERT_CSV)

static int line_ends_with(const char *ts, const char *tail)
{
	char head[24];
	const char *line;
	const char *eol;
	size_t tail_len = strlen(tail);

	snprintk(head, sizeof(head), "\n%s,", ts);
	line = strstr(text, head);
	if (line == NULL) {
		return -ENOENT;
	}
	eol = strchr(line + 1, '\n');
	if (eol == NULL || (size_t)(eol - line) < tail_len) {
		return -EINVAL;
	}
	return strncmp(eol - tail_len, tail, tail_len) == 0 ? 0 : -EBADMSG;
}

/**
 * @brief The CSV gets a state and an event column: state names, FROM=>TO
 *        for transitions, and quoted event text.
 */
ZTEST(data_logger_sm_audit, test_csv_state_columns)
{
	write_flight(&data_logger_csv_formatter);
	zassert_ok(data_logger_close(&fmt_logger));
	zassert_true(read_all(fmt_logger.path) > 0);

	const char *eoh = strchr(text, '\n');

	zassert_not_null(eoh);
	zassert_ok(strncmp(eoh - strlen(",state,event"), ",state,event",
			   strlen(",state,event")),
		   "header must end with the SM columns:\n%s", text);

	zassert_ok(line_ends_with("1000", ",IDLE=>ARMED,"), "%s", text);
	zassert_ok(line_ends_with("50000000", ",ARMED,"), "%s", text);
	zassert_ok(line_ends_with("100000000",
				  ",ARMED,\"orientation, altitude "
				  "\"\"and\"\" timing\""), "%s", text);
	zassert_ok(line_ends_with("150000000", ",ARMED=>BOOST,"), "%s", text);
	zassert_not_null(strstr(text, "30.000000,"),
			 "accel sample must share the BOOST row:\n%s", text);
	zassert_ok(line_ends_with("200000000", ",BOOST,"), "%s", text);
}

#endif /* CONFIG_DATA_LOGGER_CONVERT_CSV */

#if defined(CONFIG_DATA_LOGGER_CONVERT_INFLUX)

/**
 * @brief Influx lines carry the state as a tag, and audit entries become
 *        sm_audit lines with string fields.
 */
ZTEST(data_logger_sm_audit, test_influx_state_tag_and_audit_lines)
{
	write_flight(&data_logger_influx_formatter);
	zassert_ok(data_logger_close(&fmt_logger));
	zassert_true(read_all(fmt_logger.path) > 0);

	zassert_not_null(strstr(text,
		"telemetry,type=sm_audit,state=ARMED kind=\"transition\","
		"from=\"IDLE\",to=\"ARMED\",seq=4i 1000\n"), "%s", text);
	zassert_not_null(strstr(text,
		"telemetry,type=sm_audit,state=ARMED kind=\"event\","
		"event=\"orientation, altitude \\\"and\\\" timing\",seq=5i "
		"100000000\n"), "%s", text);
	zassert_not_null(strstr(text, "telemetry,type=baro,state=ARMED temp="),
			 "%s", text);
	zassert_not_null(strstr(text, "telemetry,type=vbat voltage="),
			 "a datapoint without a state gets no tag:\n%s", text);
}

#endif /* CONFIG_DATA_LOGGER_CONVERT_INFLUX */
