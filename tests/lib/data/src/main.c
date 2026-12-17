/**
 * @file main.c
 * @brief Unit tests for the data logger core and formatter backends.
 *
 * Three test suites are defined:
 *
 *  1. **data_logger_core** — tests the core dispatch layer and
 *     data_logger_type_name() using a lightweight mock formatter.
 *     No filesystem is required; this suite always runs.
 *
 *  2. **data_logger_csv** (CONFIG_DATA_LOGGER_CONVERT_CSV) — exercises the CSV
 *     formatter against a FatFS volume backed by a Zephyr RAM disk.  The
 *     volume is declared in the DTS overlay (zephyr,fstab,fatfs automount)
 *     and mounted by Zephyr's init system before any test runs.
 *
 *  3. **data_logger_influx** (CONFIG_DATA_LOGGER_CONVERT_INFLUX) — same as above
 *     for the InfluxDB Line Protocol formatter.
 *
 *  4. **data_logger_bin_fs** (CONFIG_DATA_LOGGER_BIN_BACKEND_FS) — covers the
 *     filesystem binary backend's per-boot log sessions: which file a session
 *     claims and that re-arming appends to it rather than rotating.
 *
 * Copyright (c) 2026 Auxspace e.V.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "zephyr/logging/log.h"
#include <string.h>
#include <errno.h>

#include <zephyr/ztest.h>
#include <zephyr/fs/fs.h>

#include <aurora/lib/data_logger.h>

/* ========================================================================== */
/*  Filesystem helper (shared by CSV and InfluxDB suites)                     */
/*                                                                            */
/*  The FatFS volume on the RAM disk is declared with automount in the        */
/*  DTS overlay (zephyr,fstab,fatfs) and is mounted by Zephyr's init          */
/*  system before main() runs.  No explicit fs_mount() is needed here.        */
/* ========================================================================== */

#if defined(CONFIG_DATA_LOGGER_CONVERT_CSV) || defined(CONFIG_DATA_LOGGER_CONVERT_INFLUX)

/**
 * Read an entire file into @p buf (null-terminated).
 * @return number of bytes read, or negative errno.
 */
static int read_file(const char *path, char *buf, size_t size)
{
	struct fs_file_t f;

	fs_file_t_init(&f);

	int rc = fs_open(&f, path, FS_O_READ);

	if (rc < 0) {
		return rc;
	}

	ssize_t n = fs_read(&f, buf, size - 1);

	fs_close(&f);

	if (n < 0) {
		return (int)n;
	}

	buf[n] = '\0';
	return (int)n;
}

#endif /* CSV || INFLUX */

/* ========================================================================== */
/*  Mock formatter (used by core suite only)                                  */
/* ========================================================================== */

#if defined(CONFIG_DATA_LOGGER_MOCK)

static struct {
	int init_calls;
	int write_header_calls;
	int write_datapoint_calls;
	int flush_calls;
	int close_calls;
	int stop_calls;
	int start_calls;

	int fail_init;
	int fail_write_header;
	int fail_write_datapoint;
	int fail_flush;
	int fail_close;
	int fail_stop;
	int fail_start;

	struct datapoint last_dp;
	int ctx_token;
} mock_state;

static void mock_reset(void)
{
	memset(&mock_state, 0, sizeof(mock_state));
	mock_state.ctx_token = 0xAB;
}

static int mock_init(struct data_logger *logger, const char *path)
{
	(void)path;
	mock_state.init_calls++;
	if (mock_state.fail_init) {
		return -EIO;
	}
	logger->ctx = &mock_state.ctx_token;
	return 0;
}

static int mock_write_header(struct data_logger *logger)
{
	(void)logger;
	mock_state.write_header_calls++;
	return mock_state.fail_write_header ? -EIO : 0;
}

static int mock_write_datapoint(struct data_logger *logger,
				const struct datapoint *dp)
{
	(void)logger;
	mock_state.write_datapoint_calls++;
	mock_state.last_dp = *dp;
	return mock_state.fail_write_datapoint ? -EIO : 0;
}

static int mock_flush(struct data_logger *logger)
{
	(void)logger;
	mock_state.flush_calls++;
	return mock_state.fail_flush ? -EIO : 0;
}

static int mock_close(struct data_logger *logger)
{
	(void)logger;
	mock_state.close_calls++;
	return mock_state.fail_close ? -EIO : 0;
}

static int mock_stop(struct data_logger *logger)
{
	(void)logger;
	mock_state.stop_calls++;
	return mock_state.fail_stop ? -EIO : 0;
}

static int mock_start(struct data_logger *logger)
{
	(void)logger;
	mock_state.start_calls++;
	return mock_state.fail_start ? -EIO : 0;
}

const struct data_logger_formatter data_logger_mock_formatter = {
	.init            = mock_init,
	.write_header    = mock_write_header,
	.write_datapoint = mock_write_datapoint,
	.flush           = mock_flush,
	.close           = mock_close,
	.stop            = mock_stop,
	.start           = mock_start,
	.file_ext        = "mock",
	.name            = "mock",
};

#endif /* CONFIG_DATA_LOGGER_MOCK */

/* ========================================================================== */
/*  Suite 1: core dispatch tests (no filesystem)                              */
/* ========================================================================== */

#if defined(CONFIG_DATA_LOGGER_MOCK)

static struct data_logger logger;

static void core_before(void *fixture)
{
	(void)fixture;
	mock_reset();
	memset(&logger, 0, sizeof(logger));
}

ZTEST_SUITE(data_logger_core, NULL, NULL, core_before, NULL, NULL);

/* ---- data_logger_type_name ----------------------------------------------- */

ZTEST(data_logger_core, test_type_name_baro)
{
	zassert_str_equal(data_logger_type_name(AURORA_DATA_BARO), "baro",
			  "AURORA_DATA_BARO should map to \"baro\"");
}

ZTEST(data_logger_core, test_type_name_accel)
{
	zassert_str_equal(data_logger_type_name(AURORA_DATA_IMU_ACCEL),
			  "accel", NULL);
}

ZTEST(data_logger_core, test_type_name_imu_gyro)
{
	zassert_str_equal(data_logger_type_name(AURORA_DATA_IMU_GYRO),
			  "gyro", NULL);
}

ZTEST(data_logger_core, test_type_name_imu_mag)
{
	zassert_str_equal(data_logger_type_name(AURORA_DATA_IMU_MAG),
			  "mag", NULL);
}

ZTEST(data_logger_core, test_type_name_sentinel)
{
	zassert_str_equal(data_logger_type_name(AURORA_DATA_COUNT), "unknown",
			  "AURORA_DATA_COUNT should return \"unknown\"");
}

ZTEST(data_logger_core, test_type_name_out_of_range)
{
	zassert_str_equal(data_logger_type_name((enum aurora_data)255),
			  "unknown",
			  "Out-of-range type should return \"unknown\"");
}

/* ---- data_logger_init NULL guards ---------------------------------------- */

ZTEST(data_logger_core, test_init_null_logger)
{
	int rc = data_logger_init(NULL, "test", &data_logger_mock_formatter);

	zassert_equal(rc, -EINVAL, NULL);
	zassert_equal(mock_state.init_calls, 0, NULL);
}

ZTEST(data_logger_core, test_init_null_filename)
{
	int rc = data_logger_init(&logger, NULL, &data_logger_mock_formatter);

	zassert_equal(rc, -EINVAL, NULL);
	zassert_equal(mock_state.init_calls, 0, NULL);
}

/* ---- data_logger_init error propagation ---------------------------------- */

ZTEST(data_logger_core, test_init_formatter_init_fails)
{
	mock_state.fail_init = 1;

	int rc = data_logger_init(&logger, "test", &data_logger_mock_formatter);

	zassert_equal(rc, -EIO, NULL);
	zassert_equal(mock_state.init_calls, 1, NULL);
	zassert_equal(mock_state.write_header_calls, 0, NULL);
}

ZTEST(data_logger_core, test_init_write_header_fails)
{
	mock_state.fail_write_header = 1;

	int rc = data_logger_init(&logger, "test", &data_logger_mock_formatter);

	zassert_equal(rc, -EIO, NULL);
	zassert_equal(mock_state.write_header_calls, 1, NULL);
	zassert_equal(mock_state.close_calls, 1,
		      "close must be called to clean up after write_header "
		      "failure");
}

ZTEST(data_logger_core, test_init_success)
{
	int rc = data_logger_init(&logger, "test", &data_logger_mock_formatter);

	zassert_ok(rc, NULL);
	zassert_equal(mock_state.init_calls, 1, NULL);
	zassert_equal(mock_state.write_header_calls, 1, NULL);
	zassert_not_null(logger.fmt, NULL);
	zassert_not_null(logger.ctx, NULL);

	zassert_ok(data_logger_close(&logger), NULL);
}

/* ---- data_logger_log ----------------------------------------------------- */

ZTEST(data_logger_core, test_log_null_logger)
{
	struct datapoint dp = {0};

	zassert_equal(data_logger_write(NULL, &dp), -EINVAL, NULL);
}

ZTEST(data_logger_core, test_log_null_dp)
{
	data_logger_init(&logger, "test", &data_logger_mock_formatter);
	zassert_equal(data_logger_write(&logger, NULL), -EINVAL, NULL);
	zassert_equal(mock_state.write_datapoint_calls, 0, NULL);
	zassert_ok(data_logger_close(&logger), NULL);
}

ZTEST(data_logger_core, test_log_after_close)
{
	data_logger_init(&logger, "test", &data_logger_mock_formatter);
	data_logger_close(&logger);
	mock_reset();

	struct datapoint dp = {0};

	zassert_equal(data_logger_write(&logger, &dp), -EINVAL, NULL);
}

ZTEST(data_logger_core, test_log_delegates_datapoint)
{
	data_logger_init(&logger, "test", &data_logger_mock_formatter);
	data_logger_start(&logger);

	struct datapoint dp = {
		.timestamp_ns  = 12345ULL,
		.type          = AURORA_DATA_IMU_ACCEL,
		.channel_count = 3,
		.channels = {
			{.val1 = 1, .val2 = 0},
			{.val1 = 2, .val2 = 0},
			{.val1 = 3, .val2 = 0},
		},
	};

	zassert_ok(data_logger_write(&logger, &dp), NULL);
	zassert_equal(mock_state.write_datapoint_calls, 1, NULL);
	zassert_equal(mock_state.last_dp.timestamp_ns, 12345ULL,
		      "timestamp must be forwarded unchanged");
	zassert_equal(mock_state.last_dp.type, AURORA_DATA_IMU_ACCEL, NULL);
	zassert_equal(mock_state.last_dp.channel_count, 3, NULL);

	zassert_ok(data_logger_close(&logger), NULL);
}

ZTEST(data_logger_core, test_log_error_propagated)
{
	data_logger_init(&logger, "test", &data_logger_mock_formatter);
	data_logger_start(&logger);
	mock_state.fail_write_datapoint = 1;

	struct datapoint dp = {.type = AURORA_DATA_BARO, .channel_count = 2};

	zassert_equal(data_logger_write(&logger, &dp), -EIO, NULL);
	zassert_ok(data_logger_close(&logger), NULL);
}

/* ---- data_logger_flush --------------------------------------------------- */

ZTEST(data_logger_core, test_flush_null_logger)
{
	zassert_equal(data_logger_flush(NULL), -EINVAL, NULL);
}

ZTEST(data_logger_core, test_flush_delegates)
{
	data_logger_init(&logger, "test", &data_logger_mock_formatter);
	int before = mock_state.flush_calls;
	zassert_ok(data_logger_flush(&logger), NULL);
	zassert_equal(mock_state.flush_calls, before + 1, NULL);

	zassert_ok(data_logger_close(&logger), NULL);
}

ZTEST(data_logger_core, test_flush_error_propagated)
{
	data_logger_init(&logger, "test", &data_logger_mock_formatter);
	mock_state.fail_flush = 1;
	zassert_equal(data_logger_flush(&logger), -EIO, NULL);

	zassert_ok(data_logger_close(&logger), NULL);
}

/* ---- data_logger_close --------------------------------------------------- */

ZTEST(data_logger_core, test_close_null_logger)
{
	zassert_equal(data_logger_close(NULL), -EINVAL, NULL);
}

ZTEST(data_logger_core, test_close_resets_fields)
{
	data_logger_init(&logger, "test", &data_logger_mock_formatter);
	zassert_ok(data_logger_close(&logger), NULL);
	zassert_equal(mock_state.close_calls, 1, NULL);
	zassert_is_null(logger.fmt, "logger.fmt must be NULL after close");
	zassert_is_null(logger.ctx, "logger.ctx must be NULL after close");
}

ZTEST(data_logger_core, test_close_error_propagated)
{
	data_logger_init(&logger, "test", &data_logger_mock_formatter);
	mock_state.fail_close = 1;
	zassert_equal(data_logger_close(&logger), -EIO, NULL);
	/* Fields must be reset even on error. */
	zassert_is_null(logger.fmt, NULL);
	zassert_is_null(logger.ctx, NULL);
	/* The state is embedded and deliberately outlives close: it carries
	 * the mutex a concurrent writer may still be queued on. Only the
	 * running flag is cleared.
	 */
	zassert_equal(atomic_get(&logger.state.running), 0, NULL);
	zassert_true(logger.state.mutex_ready, NULL);
}

/* ---- data_logger_stop --------------------------------------------------- */

ZTEST(data_logger_core, test_stop_null_logger)
{
	zassert_equal(data_logger_stop(NULL), -EINVAL, NULL);
}

ZTEST(data_logger_core, test_stop_delegates)
{
	data_logger_init(&logger, "test", &data_logger_mock_formatter);
	int before = mock_state.stop_calls;
	zassert_ok(data_logger_stop(&logger), NULL);
	zassert_equal(mock_state.stop_calls, before + 1, NULL);

	/* start again */
	zassert_ok(data_logger_start(&logger), NULL);

	zassert_ok(data_logger_close(&logger), NULL);
}

ZTEST(data_logger_core, test_stop_error_propagated)
{
	data_logger_init(&logger, "test", &data_logger_mock_formatter);
	mock_state.fail_stop = 1;
	zassert_equal(data_logger_stop(&logger), -EIO, NULL);

	zassert_ok(data_logger_close(&logger), NULL);
}

/* ---- data_logger_start --------------------------------------------------- */

ZTEST(data_logger_core, test_start_null_logger)
{
	zassert_equal(data_logger_start(NULL), -EINVAL, NULL);
}

ZTEST(data_logger_core, test_start_delegates)
{
	data_logger_init(&logger, "test", &data_logger_mock_formatter);
	int before = mock_state.start_calls;
	zassert_ok(data_logger_start(&logger), NULL);
	zassert_equal(mock_state.start_calls, before + 1, NULL);

	zassert_ok(data_logger_close(&logger), NULL);
}

ZTEST(data_logger_core, test_start_error_propagated)
{
	data_logger_init(&logger, "test", &data_logger_mock_formatter);
	mock_state.fail_start = 1;
	zassert_equal(data_logger_start(&logger), -EIO, NULL);

	zassert_ok(data_logger_close(&logger), NULL);
}

/* ---- Registry: data_logger_get ------------------------------------------ */

ZTEST(data_logger_core, test_registry_get_after_init)
{
	zassert_ok(data_logger_init(&logger, "test", &data_logger_mock_formatter), NULL);

	struct data_logger *found = data_logger_get("test");

	zassert_equal(found, &logger,
		      "data_logger_get must return the registered logger");

	zassert_ok(data_logger_close(&logger), NULL);
}

ZTEST(data_logger_core, test_registry_get_not_found)
{
	struct data_logger *found = data_logger_get("nonexistent");

	zassert_is_null(found,
			"data_logger_get must return NULL for unknown name");
}

ZTEST(data_logger_core, test_registry_get_removed_after_close)
{
	zassert_ok(data_logger_init(&logger, "gone",
				    &data_logger_mock_formatter), NULL);
	zassert_ok(data_logger_close(&logger), NULL);

	struct data_logger *found = data_logger_get("gone");

	zassert_is_null(found,
			"Closed logger must be removed from the registry");
}

/* ---- Registry: data_logger_foreach -------------------------------------- */

static int foreach_count;
static struct data_logger *foreach_last;

static void counting_cb(struct data_logger *l, void *user_data)
{
	foreach_count++;
	foreach_last = l;
	int *acc = user_data;
	if (acc != NULL) {
		(*acc)++;
	}
}

ZTEST(data_logger_core, test_registry_foreach_empty)
{
	foreach_count = 0;
	foreach_last = NULL;

	data_logger_foreach(counting_cb, NULL);

	zassert_equal(foreach_count, 0,
		      "foreach must not invoke callback when registry is empty");
}

ZTEST(data_logger_core, test_registry_foreach_visits_logger)
{
	zassert_ok(data_logger_init(&logger, "iter",
				    &data_logger_mock_formatter), NULL);

	foreach_count = 0;
	foreach_last = NULL;
	int user_acc = 0;

	data_logger_foreach(counting_cb, &user_acc);

	zassert_equal(foreach_count, 1, NULL);
	zassert_equal(foreach_last, &logger, NULL);
	zassert_equal(user_acc, 1,
		      "user_data must be forwarded to the callback");

	zassert_ok(data_logger_close(&logger), NULL);
}

ZTEST(data_logger_core, test_registry_foreach_multiple)
{
	static struct data_logger loggers[3];

	memset(loggers, 0, sizeof(loggers));

	zassert_ok(data_logger_init(&loggers[0], "a",
				    &data_logger_mock_formatter), NULL);
	zassert_ok(data_logger_init(&loggers[1], "b",
				    &data_logger_mock_formatter), NULL);
	zassert_ok(data_logger_init(&loggers[2], "c",
				    &data_logger_mock_formatter), NULL);

	foreach_count = 0;
	data_logger_foreach(counting_cb, NULL);

	zassert_equal(foreach_count, 3,
		      "foreach must visit all registered loggers");

	zassert_ok(data_logger_close(&loggers[0]), NULL);
	zassert_ok(data_logger_close(&loggers[1]), NULL);
	zassert_ok(data_logger_close(&loggers[2]), NULL);
}

/* ---- Registry: capacity ------------------------------------------------- */

ZTEST(data_logger_core, test_registry_full)
{
	static struct data_logger loggers[CONFIG_DATA_LOGGER_MAX_LOGGERS + 1];
	int i;

	memset(loggers, 0, sizeof(loggers));

	/* Fill the registry to capacity. */
	for (i = 0; i < CONFIG_DATA_LOGGER_MAX_LOGGERS; i++) {
		char name[DATA_LOGGER_NAME_MAX];

		snprintf(name, sizeof(name), "lg%d", i);
		zassert_ok(data_logger_init(&loggers[i], name,
					    &data_logger_mock_formatter),
			   "Init of logger %d must succeed", i);
	}

	/* One more must fail with -ENOMEM. */
	int rc = data_logger_init(&loggers[i], "overflow",
				  &data_logger_mock_formatter);

	zassert_equal(rc, -ENOMEM,
		      "Exceeding MAX_LOGGERS must return -ENOMEM");

	/* Clean up. */
	for (i = 0; i < CONFIG_DATA_LOGGER_MAX_LOGGERS; i++) {
		zassert_ok(data_logger_close(&loggers[i]), NULL);
	}
}

/* ---- Full lifecycle (mock) ----------------------------------------------- */

ZTEST(data_logger_core, test_full_lifecycle)
{
	zassert_ok(data_logger_init(&logger, "test", &data_logger_mock_formatter), NULL);
	zassert_ok(data_logger_start(&logger), NULL);

	static const struct {
		enum aurora_data type;
		uint8_t channel_count;
	} cases[] = {
		{AURORA_DATA_BARO,      2},
		{AURORA_DATA_IMU_ACCEL, 3},
		{AURORA_DATA_IMU_GYRO,  3},
		{AURORA_DATA_IMU_MAG,   3},
	};

	for (int i = 0; i < (int)ARRAY_SIZE(cases); i++) {
		struct datapoint dp = {
			.timestamp_ns  = (uint64_t)(i + 1) * 10,
			.type          = cases[i].type,
			.channel_count = cases[i].channel_count,
		};
		zassert_ok(data_logger_write(&logger, &dp), NULL);
	}

	zassert_equal(mock_state.write_datapoint_calls, (int)ARRAY_SIZE(cases),
		      NULL);
	zassert_ok(data_logger_flush(&logger), NULL);
	zassert_ok(data_logger_close(&logger), NULL);
	zassert_equal(mock_state.init_calls,         1, NULL);
	zassert_equal(mock_state.write_header_calls, 1, NULL);
	zassert_equal(mock_state.flush_calls,        2, NULL);
	zassert_equal(mock_state.close_calls,        1, NULL);
}

#endif /* CONFIG_DATA_LOGGER_MOCK */

/* ========================================================================== */
/*  Suite 2: CSV formatter                                                    */
/* ========================================================================== */

#if defined(CONFIG_DATA_LOGGER_CONVERT_CSV)

#define CSV_FILE_PATH CONFIG_DATA_LOGGER_BASE_PATH "/test_0.csv"
#define CSV_BUF_SIZE 512

static struct data_logger csv_logger;

static void csv_before(void *fixture)
{
	(void)fixture;
	memset(&csv_logger, 0, sizeof(csv_logger));
	/* Remove any leftover file from a previous test. */
	fs_unlink(CSV_FILE_PATH);
}

ZTEST_SUITE(data_logger_csv, NULL, NULL, csv_before, NULL, NULL);

/**
 * @brief CSV header row is written on init.
 *
 * The first line of the file must contain "timestamp_ns" and "type".
 */
ZTEST(data_logger_csv, test_csv_header_present)
{
	char buf[CSV_BUF_SIZE];

	zassert_ok(data_logger_init(&csv_logger, "test",
				    &data_logger_csv_formatter), NULL);
	zassert_ok(data_logger_close(&csv_logger), NULL);

	int n = read_file(CSV_FILE_PATH, buf, sizeof(buf));

	zassert_true(n > 0, "File should not be empty after init+close");
	zassert_not_null(strstr(buf, "timestamp_ns"),
			 "Header must contain \"timestamp_ns\"");
}

/**
 * @brief Barometer datapoint is written with correct timestamp and type name.
 */
ZTEST(data_logger_csv, test_csv_baro_datapoint)
{
	char buf[CSV_BUF_SIZE];

	struct datapoint dp = {
		.timestamp_ns  = 1000ULL,
		.type          = AURORA_DATA_BARO,
		.channel_count = 2,
		.channels = {
			{.val1 = 23, .val2 = 500000},  /* 23.5 °C  */
			{.val1 = 101325, .val2 = 0},   /* 101325 Pa */
		},
	};

	zassert_ok(data_logger_init(&csv_logger, "test",
				    &data_logger_csv_formatter), NULL);
	zassert_ok(data_logger_start(&csv_logger), NULL);
	zassert_ok(data_logger_write(&csv_logger, &dp), NULL);
	zassert_ok(data_logger_close(&csv_logger), NULL);

	int n = read_file(CSV_FILE_PATH, buf, sizeof(buf));

	zassert_true(n > 0, "File must not be empty");
	zassert_not_null(strstr(buf, "1000"),
			 "Timestamp 1000 must appear in file");
	zassert_not_null(strstr(buf, "baro"),
			 "Type name \"baro\" must appear in data row");
	zassert_not_null(strstr(buf, "23.500000"),
			 "Temperature value 23.500000 must appear");
	zassert_not_null(strstr(buf, "101325.000000"),
			 "Pressure value 101325.000000 must appear");
}

/**
 * @brief IMU accelerometer datapoint (3 channels) is written correctly.
 */
ZTEST(data_logger_csv, test_csv_accel_datapoint)
{
	char buf[CSV_BUF_SIZE];

	struct datapoint dp = {
		.timestamp_ns  = 2000ULL,
		.type          = AURORA_DATA_IMU_ACCEL,
		.channel_count = 3,
		.channels = {
			{.val1 = 0, .val2 = 100000},  /* 0.1 m/s² x */
			{.val1 = 0, .val2 = 200000},  /* 0.2 m/s² y */
			{.val1 = 9, .val2 = 810000},  /* 9.81 m/s² z */
		},
	};

	zassert_ok(data_logger_init(&csv_logger, "test",
				    &data_logger_csv_formatter), NULL);
	zassert_ok(data_logger_start(&csv_logger), NULL);
	zassert_ok(data_logger_write(&csv_logger, &dp), NULL);
	zassert_ok(data_logger_close(&csv_logger), NULL);

	int n = read_file(CSV_FILE_PATH, buf, sizeof(buf));

	zassert_true(n > 0, NULL);
	zassert_not_null(strstr(buf, "accel"), NULL);
	zassert_not_null(strstr(buf, "0.100000"), NULL);
	zassert_not_null(strstr(buf, "0.200000"), NULL);
	zassert_not_null(strstr(buf, "9.810000"), NULL);
}

/**
 * @brief Negative channel value is serialised with a leading minus sign.
 */
ZTEST(data_logger_csv, test_csv_negative_value)
{
	char buf[CSV_BUF_SIZE];

	struct datapoint dp = {
		.timestamp_ns  = 500ULL,
		.type          = AURORA_DATA_IMU_GYRO,
		.channel_count = 1,
		.channels = {
			{.val1 = -5, .val2 = -250000},  /* -5.25 °/s */
		},
	};

	zassert_ok(data_logger_init(&csv_logger, "test",
				    &data_logger_csv_formatter), NULL);
	zassert_ok(data_logger_start(&csv_logger), NULL);
	zassert_ok(data_logger_write(&csv_logger, &dp), NULL);
	zassert_ok(data_logger_close(&csv_logger), NULL);

	int n = read_file(CSV_FILE_PATH, buf, sizeof(buf));

	zassert_true(n > 0, NULL);
	zassert_not_null(strstr(buf, "-5.250000"),
			 "Negative value must be prefixed with '-'");
}

/**
 * @brief Multiple datapoints produce one data row (DATA_LOGGER_CSV_WINDOW_NS).
 */
ZTEST(data_logger_csv, test_csv_multiple_data_single_row)
{
	char buf[CSV_BUF_SIZE];

	zassert_ok(data_logger_init(&csv_logger, "test",
				    &data_logger_csv_formatter), NULL);
	zassert_ok(data_logger_start(&csv_logger), NULL);

	for (int i = 0; i < 3; i++) {
		struct datapoint dp = {
			.timestamp_ns  = (uint64_t)(i + 1) * 100,
			.type          = AURORA_DATA_BARO,
			.channel_count = 2,
			.channels = {
				{.val1 = 20 + i, .val2 = 0},
				{.val1 = 101000 + i * 100, .val2 = 0},
			},
		};
		zassert_ok(data_logger_write(&csv_logger, &dp), NULL);
	}

	zassert_ok(data_logger_close(&csv_logger), NULL);

	int n = read_file(CSV_FILE_PATH, buf, sizeof(buf));

	zassert_true(n > 0, NULL);

	/* Count newlines: 1 header + 1 data rows = 2 lines. */
	int newlines = 0;

	for (int i = 0; i < n; i++) {
		if (buf[i] == '\n') {
			newlines++;
		}
	}

	zassert_equal(newlines, 2,
		      "Expected 1 header row + 1 data row = 2 newlines");
}


/**
 * @brief Multiple datapoints produce multiple data rows (DATA_LOGGER_CSV_WINDOW_NS).
 */
ZTEST(data_logger_csv, test_csv_multiple_rows)
{
	char buf[CSV_BUF_SIZE];

	zassert_ok(data_logger_init(&csv_logger, "test",
				    &data_logger_csv_formatter), NULL);
	zassert_ok(data_logger_start(&csv_logger), NULL);

	for (int i = 0; i < 3; i++) {
		struct datapoint dp = {
			.timestamp_ns  = (uint64_t)(i + 1) * 10000001,
			.type          = AURORA_DATA_BARO,
			.channel_count = 2,
			.channels = {
				{.val1 = 20 + i, .val2 = 0},
				{.val1 = 101000 + i * 100, .val2 = 0},
			},
		};
		zassert_ok(data_logger_write(&csv_logger, &dp), NULL);
	}

	zassert_ok(data_logger_close(&csv_logger), NULL);

	int n = read_file(CSV_FILE_PATH, buf, sizeof(buf));

	zassert_true(n > 0, NULL);

	/* Count newlines: 1 header + 3 data rows = 4 lines. */
	int newlines = 0;

	for (int i = 0; i < n; i++) {
		if (buf[i] == '\n') {
			newlines++;
		}
	}

	zassert_equal(newlines, 4,
		      "Expected 1 header row + 3 data row = 4 newlines");
}

#endif /* CONFIG_DATA_LOGGER_CONVERT_CSV */

/* ================================================================== */
/*  Suite 3: InfluxDB Line Protocol formatter                          */
/* ================================================================== */

#if defined(CONFIG_DATA_LOGGER_CONVERT_INFLUX)

#define INFLUX_FILE_PATH CONFIG_DATA_LOGGER_BASE_PATH "/test_0.influx"
#define INFLUX_BUF_SIZE 512

static struct data_logger influx_logger;

static void influx_before(void *fixture)
{
	(void)fixture;
	memset(&influx_logger, 0, sizeof(influx_logger));
	fs_unlink(INFLUX_FILE_PATH);
}

ZTEST_SUITE(data_logger_influx, NULL, NULL, influx_before, NULL, NULL);

/**
 * @brief InfluxDB init produces no header row (file stays empty on close).
 */
ZTEST(data_logger_influx, test_influx_no_header)
{
	char buf[INFLUX_BUF_SIZE];

	zassert_ok(data_logger_init(&influx_logger, "test",
				    &data_logger_influx_formatter), NULL);
	zassert_ok(data_logger_close(&influx_logger), NULL);

	int n = read_file(INFLUX_FILE_PATH, buf, sizeof(buf));

	zassert_equal(n, 0, "InfluxDB formatter must not write a header row");
}

/**
 * @brief Barometer datapoint produces correct InfluxDB line.
 *
 * Expected format:
 *   telemetry,type=baro temp=23.500000,pres=101325.000000 1000\n
 */
ZTEST(data_logger_influx, test_influx_baro_line)
{
	char buf[INFLUX_BUF_SIZE];

	struct datapoint dp = {
		.timestamp_ns  = 1000ULL,
		.type          = AURORA_DATA_BARO,
		.channel_count = 2,
		.channels = {
			{.val1 = 23, .val2 = 500000},  /* 23.5 °C  */
			{.val1 = 101325, .val2 = 0},   /* 101325 Pa */
		},
	};

	zassert_ok(data_logger_init(&influx_logger, "test",
				    &data_logger_influx_formatter), NULL);
	zassert_ok(data_logger_start(&influx_logger), NULL);
	zassert_ok(data_logger_write(&influx_logger, &dp), NULL);
	zassert_ok(data_logger_close(&influx_logger), NULL);

	int n = read_file(INFLUX_FILE_PATH, buf, sizeof(buf));

	zassert_true(n > 0, "File must not be empty after logging");

	/* Measurement tag and type */
	zassert_not_null(strstr(buf, "telemetry,type=baro"),
			 "Line must start with \"telemetry,type=baro\"");

	/* Field names */
	zassert_not_null(strstr(buf, "temp="),
			 "Baro line must contain temp field");
	zassert_not_null(strstr(buf, "pres="),
			 "Baro line must contain pres field");

	/* Field values */
	zassert_not_null(strstr(buf, "23.500000"), NULL);
	zassert_not_null(strstr(buf, "101325.000000"), NULL);

	/* Timestamp at end of line */
	zassert_not_null(strstr(buf, "1000"),
			 "Timestamp 1000 must be present");
}

/**
 * @brief IMU gyroscope datapoint uses x/y/z field names.
 */
ZTEST(data_logger_influx, test_influx_imu_gyro_fields)
{
	char buf[INFLUX_BUF_SIZE];

	struct datapoint dp = {
		.timestamp_ns  = 2500ULL,
		.type          = AURORA_DATA_IMU_GYRO,
		.channel_count = 3,
		.channels = {
			{.val1 = 1, .val2 = 100000},
			{.val1 = 2, .val2 = 200000},
			{.val1 = 3, .val2 = 300000},
		},
	};

	zassert_ok(data_logger_init(&influx_logger, "test",
				    &data_logger_influx_formatter), NULL);
	zassert_ok(data_logger_start(&influx_logger), NULL);
	zassert_ok(data_logger_write(&influx_logger, &dp), NULL);
	zassert_ok(data_logger_close(&influx_logger), NULL);

	read_file(INFLUX_FILE_PATH, buf, sizeof(buf));

	zassert_not_null(strstr(buf, "type=gyro"), NULL);
	zassert_not_null(strstr(buf, "x="), "IMU line must contain x field");
	zassert_not_null(strstr(buf, "y="), "IMU line must contain y field");
	zassert_not_null(strstr(buf, "z="), "IMU line must contain z field");
	zassert_not_null(strstr(buf, "1.100000"), NULL);
	zassert_not_null(strstr(buf, "2.200000"), NULL);
	zassert_not_null(strstr(buf, "3.300000"), NULL);
}

/**
 * @brief Negative channel value is serialised with a leading minus sign.
 */
ZTEST(data_logger_influx, test_influx_negative_value)
{
	char buf[INFLUX_BUF_SIZE];

	struct datapoint dp = {
		.timestamp_ns  = 300ULL,
		.type          = AURORA_DATA_IMU_ACCEL,
		.channel_count = 1,
		.channels = {
			{.val1 = -9, .val2 = -810000},  /* -9.81 m/s² */
		},
	};

	zassert_ok(data_logger_init(&influx_logger, "test",
				    &data_logger_influx_formatter), NULL);
	zassert_ok(data_logger_start(&influx_logger), NULL);
	zassert_ok(data_logger_write(&influx_logger, &dp), NULL);
	zassert_ok(data_logger_close(&influx_logger), NULL);

	read_file(INFLUX_FILE_PATH, buf, sizeof(buf));

	zassert_not_null(strstr(buf, "-9.810000"),
			 "Negative value must appear with leading '-'");
}

/**
 * @brief Multiple datapoints produce one line each (no blank lines).
 */
ZTEST(data_logger_influx, test_influx_multiple_lines)
{
	char buf[INFLUX_BUF_SIZE];

	zassert_ok(data_logger_init(&influx_logger, "test",
				    &data_logger_influx_formatter), NULL);
	zassert_ok(data_logger_start(&influx_logger), NULL);

	static const enum aurora_data types[] = {
		AURORA_DATA_BARO,
		AURORA_DATA_IMU_ACCEL,
		AURORA_DATA_IMU_GYRO,
		AURORA_DATA_IMU_MAG,
	};

	for (int i = 0; i < (int)ARRAY_SIZE(types); i++) {
		uint8_t ch = (types[i] == AURORA_DATA_BARO) ? 2 : 3;
		struct datapoint dp = {
			.timestamp_ns  = (uint64_t)(i + 1) * 10,
			.type          = types[i],
			.channel_count = ch,
		};
		zassert_ok(data_logger_write(&influx_logger, &dp), NULL);
	}

	zassert_ok(data_logger_close(&influx_logger), NULL);

	int n = read_file(INFLUX_FILE_PATH, buf, sizeof(buf));

	zassert_true(n > 0, NULL);

	/* Exactly 4 newlines: one per datapoint, no header. */
	int newlines = 0;

	for (int i = 0; i < n; i++) {
		if (buf[i] == '\n') {
			newlines++;
		}
	}

	zassert_equal(newlines, 4,
		      "Expected exactly 4 lines (one per datapoint)");
}

#endif /* CONFIG_DATA_LOGGER_CONVERT_INFLUX */

/* ================================================================== */
/*  Suite 4: binary → text round-trip via data_logger_convert          */
/* ================================================================== */

/* CONVERT_CSV only builds the formatter; data_logger_convert() itself comes
 * with CONVERT, which is off by default for the FS backend.
 */
#if defined(CONFIG_DATA_LOGGER_BIN) && defined(CONFIG_DATA_LOGGER_CONVERT) && \
	defined(CONFIG_DATA_LOGGER_CONVERT_CSV)

#include <zephyr/storage/flash_map.h>
#include <zephyr/devicetree.h>

#define RT_CSV_PATH CONFIG_DATA_LOGGER_BASE_PATH "/rt.csv"
#define RT_FLIGHT_LOG_ID DT_FIXED_PARTITION_ID(DT_CHOSEN(auxspace_flight_log))

static struct data_logger rt_logger;

/* Erase the flight_log partition so each test starts on virgin (0xFF)
 * flash; otherwise leftover frames from a prior test would be picked up
 * by data_logger_convert via the flight_id mismatch boundary, but only
 * after at least one valid frame — which is fragile. Wipe to be safe.
 */
static void rt_before(void *fixture)
{
	(void)fixture;
	memset(&rt_logger, 0, sizeof(rt_logger));
	fs_unlink(RT_CSV_PATH);

	const struct flash_area *fa;

	if (flash_area_open(RT_FLIGHT_LOG_ID, &fa) == 0) {
		(void)flash_area_erase(fa, 0, fa->fa_size);
		flash_area_close(fa);
	}
}

ZTEST_SUITE(data_logger_convert, NULL, NULL, rt_before, NULL, NULL);

/**
 * @brief Write datapoints to the raw-flash binary log, convert to CSV,
 *        and verify lossless reconstruction of the channels.
 *
 * Per-record timestamps are stored as a µs delta from each frame's
 * base_ts_ns; sub-µs precision is intentionally dropped, so we don't
 * assert on the exact reconstructed timestamp here. The channel
 * sensor_value pairs are preserved bit-exactly.
 */
ZTEST(data_logger_convert, test_bin_to_csv_roundtrip)
{
	char buf[1024];

	zassert_ok(data_logger_init(&rt_logger, "rt",
				    &data_logger_bin_formatter), NULL);
	zassert_ok(data_logger_start(&rt_logger), NULL);

	struct datapoint dp = {
		.timestamp_ns  = 1234ULL,
		.type          = AURORA_DATA_BARO,
		.channel_count = 2,
		.channels = {
			{.val1 = 25, .val2 = 500000},
			{.val1 = 101500, .val2 = 0},
		},
	};

	zassert_ok(data_logger_write(&rt_logger, &dp), NULL);

	struct datapoint dp2 = {
		.timestamp_ns  = 2345ULL,
		.type          = AURORA_DATA_IMU_ACCEL,
		.channel_count = 3,
		.channels = {
			{.val1 = 1, .val2 = 100000},
			{.val1 = 2, .val2 = 200000},
			{.val1 = 9, .val2 = 810000},
		},
	};

	zassert_ok(data_logger_write(&rt_logger, &dp2), NULL);
	zassert_ok(data_logger_close(&rt_logger), NULL);

	zassert_ok(data_logger_convert(&data_logger_csv_formatter,
				       RT_CSV_PATH),
		   "convert must succeed");

	int n = read_file(RT_CSV_PATH, buf, sizeof(buf));

	zassert_true(n > 0, "CSV output must not be empty");
	zassert_not_null(strstr(buf, "timestamp_ns"),
			 "Converted CSV must include a header row");
	zassert_not_null(strstr(buf, "baro"), NULL);
	zassert_not_null(strstr(buf, "25.500000"), NULL);
	zassert_not_null(strstr(buf, "101500.000000"), NULL);
	zassert_not_null(strstr(buf, "accel"), NULL);
	zassert_not_null(strstr(buf, "9.810000"), NULL);
}

/**
 * @brief Flight metadata survives the round trip as CSV comment lines.
 *
 * Metadata written before the first record goes above the column header;
 * a later block (a re-arm in the same log) lands between rows.  Neither may
 * be decoded as records.
 */
ZTEST(data_logger_convert, test_bin_to_csv_meta)
{
	char buf[1024];

	zassert_ok(data_logger_init(&rt_logger, "rt",
				    &data_logger_bin_formatter), NULL);
	zassert_ok(data_logger_write_meta(&rt_logger,
					  "fw=1.2.3\ncal.g_mag=9.810000\n"),
		   NULL);
	zassert_ok(data_logger_start(&rt_logger), NULL);

	struct datapoint dp = {
		.timestamp_ns  = 1234ULL,
		.type          = AURORA_DATA_BARO,
		.channel_count = 2,
		.channels = {
			{.val1 = 25, .val2 = 500000},
			{.val1 = 101500, .val2 = 0},
		},
	};

	zassert_ok(data_logger_write(&rt_logger, &dp), NULL);
	zassert_ok(data_logger_write_meta(&rt_logger, "rearm=1"), NULL);
	/* Timestamps are rebuilt from each frame's uptime base, so the rows
	 * are told apart by value.
	 */
	dp.channels[0].val1 = 26;
	zassert_ok(data_logger_write(&rt_logger, &dp), NULL);
	zassert_ok(data_logger_close(&rt_logger), NULL);

	zassert_ok(data_logger_convert(&data_logger_csv_formatter,
				       RT_CSV_PATH), NULL);

	int n = read_file(RT_CSV_PATH, buf, sizeof(buf));

	zassert_true(n > 0, NULL);
	zassert_equal(strncmp(buf, "# fw=1.2.3\n# cal.g_mag=9.810000\n"
			      "timestamp_ns,",
			      strlen("# fw=1.2.3\n# cal.g_mag=9.810000\n"
				     "timestamp_ns,")), 0,
		      "Leading metadata must precede the header row:\n%s", buf);

	const char *rearm = strstr(buf, "\n# rearm=1\n");
	const char *first_row = strstr(buf, "25.500000");

	zassert_not_null(rearm, "Mid-log metadata must be kept:\n%s", buf);
	zassert_not_null(first_row, NULL);
	zassert_true(first_row < rearm,
		     "Mid-log metadata must stay in stream order");
	zassert_not_null(strstr(rearm, "26.500000"), NULL);
}

static int count_substr(const char *hay, const char *needle)
{
	int n = 0;

	for (const char *p = strstr(hay, needle); p != NULL;
	     p = strstr(p + 1, needle)) {
		n++;
	}
	return n;
}

#define RT_META_HEAD "# fw=ring\ntimestamp_ns,"

/**
 * @brief The metadata survives a ring that wraps on the pad.
 *
 * Enough pre-boost records to overwrite the whole ring, metadata frame
 * included; the copy written at BOOST must take its place above the header.
 */
ZTEST(data_logger_convert, test_convert_meta_survives_wrap)
{
	static char buf[8192];
	const struct flash_area *fa;

	zassert_ok(flash_area_open(RT_FLIGHT_LOG_ID, &fa), NULL);
	const size_t ring_frames = fa->fa_size / CONFIG_DATA_LOGGER_BIN_FRAME_SIZE;
	flash_area_close(fa);

	const size_t recs_per_frame =
		(CONFIG_DATA_LOGGER_BIN_FRAME_SIZE -
		 sizeof(struct aurora_bin_frame_header)) /
		sizeof(struct aurora_bin_record);
	struct datapoint dp = {
		.timestamp_ns  = 1ULL,
		.type          = AURORA_DATA_BARO,
		.channel_count = 1,
	};

	zassert_ok(data_logger_init(&rt_logger, "rt",
				    &data_logger_bin_formatter), NULL);
	zassert_ok(data_logger_write_meta(&rt_logger, "fw=ring\n"), NULL);
	zassert_ok(data_logger_start(&rt_logger), NULL);

	for (size_t i = 0; i < (ring_frames + 2) * recs_per_frame; i++) {
		dp.channels[0].val1 = (int32_t)(i % 1000);
		zassert_ok(data_logger_write(&rt_logger, &dp), NULL);
	}

	zassert_ok(data_logger_event(&rt_logger, DLE_BOOST), NULL);
	dp.channels[0].val1 = 7777;
	zassert_ok(data_logger_write(&rt_logger, &dp), NULL);
	zassert_ok(data_logger_close(&rt_logger), NULL);

	zassert_ok(data_logger_convert(&data_logger_csv_formatter,
				       RT_CSV_PATH), NULL);

	zassert_true(read_file(RT_CSV_PATH, buf, sizeof(buf)) > 0, NULL);
	zassert_equal(strncmp(buf, RT_META_HEAD, strlen(RT_META_HEAD)), 0,
		      "The BOOST copy must head the CSV:\n%.200s", buf);
	zassert_equal(count_substr(buf, "# fw=ring"), 1, NULL);
	zassert_not_null(strstr(buf, "7777.000000"), NULL);
}

/**
 * @brief The BOOST copy is written, but not listed when the original
 *        survived.
 */
ZTEST(data_logger_convert, test_convert_meta_copy_not_repeated)
{
	static uint8_t frame[CONFIG_DATA_LOGGER_BIN_FRAME_SIZE];
	const struct aurora_bin_frame_header *h =
		(const struct aurora_bin_frame_header *)frame;
	const struct flash_area *fa;
	char buf[1024];
	struct datapoint dp = {
		.timestamp_ns  = 1ULL,
		.type          = AURORA_DATA_BARO,
		.channel_count = 1,
		.channels = {{.val1 = 11, .val2 = 0}},
	};

	zassert_ok(data_logger_init(&rt_logger, "rt",
				    &data_logger_bin_formatter), NULL);
	zassert_ok(data_logger_write_meta(&rt_logger, "fw=ring\n"), NULL);
	zassert_ok(data_logger_start(&rt_logger), NULL);
	zassert_ok(data_logger_write(&rt_logger, &dp), NULL);
	zassert_ok(data_logger_event(&rt_logger, DLE_BOOST), NULL);
	/* Another type, so the CSV does not merge both into one cell. */
	dp.type = AURORA_DATA_IMU_ACCEL;
	dp.channels[0].val1 = 22;
	zassert_ok(data_logger_write(&rt_logger, &dp), NULL);
	zassert_ok(data_logger_close(&rt_logger), NULL);

	/* seq 0 metadata, 1 the pre-boost record, 2 the copy. */
	zassert_ok(flash_area_open(RT_FLIGHT_LOG_ID, &fa), NULL);
	zassert_ok(flash_area_read(fa, 2 * sizeof(frame), frame,
				   sizeof(frame)), NULL);
	flash_area_close(fa);
	zassert_equal(h->seq, 2U, NULL);
	zassert_equal(h->flags, AURORA_BIN_FRAME_FLAG_META |
				AURORA_BIN_FRAME_FLAG_META_COPY, NULL);
	zassert_str_equal((const char *)frame + sizeof(*h), "fw=ring\n");

	zassert_ok(data_logger_convert(&data_logger_csv_formatter,
				       RT_CSV_PATH), NULL);

	zassert_true(read_file(RT_CSV_PATH, buf, sizeof(buf)) > 0, NULL);
	zassert_equal(strncmp(buf, RT_META_HEAD, strlen(RT_META_HEAD)), 0,
		      "%s", buf);
	zassert_equal(count_substr(buf, "# fw=ring"), 1,
		      "The copy must not repeat the original:\n%s", buf);
	zassert_not_null(strstr(buf, "11.000000"), NULL);
	zassert_not_null(strstr(buf, "22.000000"), NULL);
}

/**
 * @brief Frames left by an earlier boot's flight do not hide the new one.
 *
 * A flight armed late after boot used to get a larger uptime-based
 * flight_id than a flight armed early after the next boot, so the
 * converter's highest-id scan picked the stale frames past the new flight's
 * end.  Plant such a frame in the last slot and check the new flight wins.
 */
ZTEST(data_logger_convert, test_convert_skips_stale_flight)
{
	static uint8_t stale[CONFIG_DATA_LOGGER_BIN_FRAME_SIZE];
	const struct flash_area *fa;
	char buf[1024];

	memset(stale, 0xFF, sizeof(stale));

	struct aurora_bin_frame_header *h =
		(struct aurora_bin_frame_header *)stale;
	struct aurora_bin_record *rec =
		(struct aurora_bin_record *)(stale + sizeof(*h));

	memcpy(h->magic, AURORA_BIN_FRAME_MAGIC, sizeof(h->magic));
	h->version    = AURORA_BIN_VERSION;
	h->flags      = 0;
	h->reserved1  = 0;
	h->seq        = 7;
	h->flight_id  = 1000000000000000ULL; /* ~11.6 days of uptime in ns */
	h->base_ts_ns = 0;
	rec->type          = (uint8_t)AURORA_DATA_BARO;
	rec->channel_count = 2;
	rec->ts_delta_us   = 0;
	rec->flags         = 0; /* written before records carried a state */
	rec->sm_state      = 0;
	rec->channels[0].val1 = 99;
	rec->channels[0].val2 = 0;
	rec->channels[1].val1 = 100000;
	rec->channels[1].val2 = 0;

	zassert_ok(flash_area_open(RT_FLIGHT_LOG_ID, &fa), NULL);
	zassert_ok(flash_area_write(fa, fa->fa_size - sizeof(stale), stale,
				    sizeof(stale)), NULL);
	flash_area_close(fa);

	struct datapoint dp = {
		.timestamp_ns  = 1234ULL,
		.type          = AURORA_DATA_BARO,
		.channel_count = 2,
		.channels = {
			{.val1 = 25, .val2 = 500000},
			{.val1 = 101500, .val2 = 0},
		},
	};

	zassert_ok(data_logger_init(&rt_logger, "rt",
				    &data_logger_bin_formatter), NULL);
	zassert_ok(data_logger_start(&rt_logger), NULL);
	zassert_ok(data_logger_write(&rt_logger, &dp), NULL);
	zassert_ok(data_logger_close(&rt_logger), NULL);

	zassert_ok(data_logger_convert(&data_logger_csv_formatter,
				       RT_CSV_PATH), NULL);

	int n = read_file(RT_CSV_PATH, buf, sizeof(buf));

	zassert_true(n > 0, NULL);
	zassert_not_null(strstr(buf, "25.500000"),
			 "The new flight must be converted:\n%s", buf);
	zassert_is_null(strstr(buf, "99.000000"),
			"The stale flight must not be:\n%s", buf);
}

/**
 * @brief Conversion of a freshly-erased partition produces a header-only
 *        CSV (no records) and returns success.
 */
ZTEST(data_logger_convert, test_convert_empty_partition)
{
	char buf[256];

	zassert_ok(data_logger_convert(&data_logger_csv_formatter,
				       RT_CSV_PATH),
		   "convert on empty partition must succeed");

	int n = read_file(RT_CSV_PATH, buf, sizeof(buf));

	zassert_true(n > 0, "CSV must at least carry the header row");
	zassert_not_null(strstr(buf, "timestamp_ns"), NULL);
}

extern struct k_msgq log_msgq;
extern struct k_msgq sm_audit_msgq;

static K_THREAD_STACK_DEFINE(e2e_logger_stack, 4096);
static struct k_thread e2e_logger_thread;

/* The row in @p csv that starts with timestamp @p ts, or NULL. */
static const char *csv_row(const char *csv, const char *ts)
{
	char head[24];

	snprintk(head, sizeof(head), "\n%s,", ts);
	return strstr(csv, head);
}

/**
 * @brief State machine audit entries end up in the flight log, including
 *        the ones from before it opened, with their own timestamps.
 *
 * Runs the real logger thread: the entries queued before the log is live
 * must lead the converted CSV, at the time they happened rather than the
 * time the log opened, and the datapoints must carry the state.
 */
ZTEST(data_logger_convert, test_sm_audit_in_flight_log)
{
	static char csv[2048];
	const struct dl_sm_audit init = {
		.kind = DL_SM_AUDIT_EVENT, .from = 0, .to = 0, .event = 0,
	};
	const struct dl_sm_audit arm = {
		.kind = DL_SM_AUDIT_TRANSITION, .from = 0, .to = 1,
	};
	const struct dl_sm_audit boost = {
		.kind = DL_SM_AUDIT_TRANSITION, .from = 1, .to = 2,
	};

	k_msgq_purge(&log_msgq);
	k_msgq_purge(&sm_audit_msgq);

	/* Before the log exists: boot and arming. */
	data_logger_sm_audit(1000, &init);
	data_logger_sm_audit(50000000, &arm); /* past any CSV row window */

	zassert_ok(data_logger_init(&sm_logger, "e2e",
				    &data_logger_bin_formatter), NULL);
	data_logger_set_default(&sm_logger);
	zassert_ok(data_logger_start(&sm_logger), NULL);
	atomic_set(&sm_logger_live, 1);

	k_thread_create(&e2e_logger_thread, e2e_logger_stack,
			K_THREAD_STACK_SIZEOF(e2e_logger_stack), logger_task,
			NULL, NULL, NULL, K_PRIO_PREEMPT(5), 0, K_NO_WAIT);

	const uint64_t t0 = k_ticks_to_ns_floor64(k_uptime_ticks());
	struct datapoint baro = {
		.timestamp_ns = t0,
		.type = AURORA_DATA_BARO,
		.channel_count = 2,
		.channels = {{21, 0}, {99, 0}},
	};

	log_enqueue(&baro);
	k_sleep(K_MSEC(20));
	data_logger_sm_audit(t0 + 50000000, &boost);
	baro.timestamp_ns = t0 + 100000000;
	baro.channels[0].val1 = 22;
	log_enqueue(&baro);
	k_sleep(K_MSEC(20));

	atomic_set(&sm_logger_live, 0);
	k_thread_abort(&e2e_logger_thread);
	zassert_ok(data_logger_stop(&sm_logger), NULL);
	zassert_ok(data_logger_close(&sm_logger), NULL);
	data_logger_set_default(NULL);

	zassert_equal(k_msgq_num_used_get(&sm_audit_msgq), 0,
		      "the live log must have taken every audit entry");

	zassert_ok(data_logger_convert(&data_logger_csv_formatter,
				       RT_CSV_PATH), NULL);
	zassert_true(read_file(RT_CSV_PATH, csv, sizeof(csv)) > 0, NULL);

	const char *r_init = csv_row(csv, "1000");
	const char *r_arm = csv_row(csv, "50000000");
	const char *r_baro = strstr(csv, "21.000000");
	const char *r_baro2 = strstr(csv, "22.000000");

	zassert_not_null(r_init, "boot entry must keep its time:\n%s", csv);
	zassert_not_null(r_arm, "arm entry must keep its time:\n%s", csv);
	zassert_not_null(r_baro, "%s", csv);
	zassert_not_null(r_baro2, "%s", csv);
	zassert_true(r_init < r_arm && r_arm < r_baro,
		     "the backlog must lead the log:\n%s", csv);
	zassert_not_null(strstr(r_init, ",IDLE,\"state machine initialized\"\n"),
			 "%s", csv);
	zassert_not_null(strstr(r_arm, ",IDLE=>ARMED,\n"), "%s", csv);
	zassert_not_null(strstr(r_baro, ",ARMED,\n"),
			 "a sample taken while armed must say so:\n%s", csv);
	zassert_not_null(strstr(csv, ",ARMED=>BOOST,\n"), "%s", csv);
	zassert_not_null(strstr(r_baro2, ",BOOST,\n"), "%s", csv);
}

#endif /* CONFIG_DATA_LOGGER_BIN && CONFIG_DATA_LOGGER_CONVERT[_CSV] */

/* ================================================================== */
/*  Suite 5: flash backend on-flash layout & single-instance semantics */
/* ================================================================== */

#if defined(CONFIG_DATA_LOGGER_BIN) && defined(CONFIG_DATA_LOGGER_BIN_BACKEND_FLASH)

#include <zephyr/storage/flash_map.h>
#include <zephyr/devicetree.h>

#define FLASH_LOG_ID DT_FIXED_PARTITION_ID(DT_CHOSEN(auxspace_flight_log))
#define BIN_FRAME_BYTES ((size_t)CONFIG_DATA_LOGGER_BIN_FRAME_SIZE)

static struct data_logger flash_logger;

static void flash_before(void *fixture)
{
	(void)fixture;
	memset(&flash_logger, 0, sizeof(flash_logger));

	const struct flash_area *fa;

	if (flash_area_open(FLASH_LOG_ID, &fa) == 0) {
		(void)flash_area_erase(fa, 0, fa->fa_size);
		flash_area_close(fa);
	}
}

ZTEST_SUITE(data_logger_flash, NULL, NULL, flash_before, NULL, NULL);

static int flash_read_frame(off_t off, void *buf, size_t len)
{
	const struct flash_area *fa;
	int rc = flash_area_open(FLASH_LOG_ID, &fa);

	if (rc != 0) {
		return rc;
	}
	rc = flash_area_read(fa, off, buf, len);
	flash_area_close(fa);
	return rc;
}

/**
 * @brief A single datapoint produces a valid frame at offset 0 with the
 *        record placed immediately after the 32-byte header.
 */
ZTEST(data_logger_flash, test_flash_frame_layout)
{
	uint8_t frame[BIN_FRAME_BYTES];

	struct datapoint dp = {
		.timestamp_ns  = 1000ULL,
		.type          = AURORA_DATA_BARO,
		.channel_count = 2,
		.channels = {
			{.val1 = 23, .val2 = 500000},
			{.val1 = 101325, .val2 = 0},
		},
	};

	zassert_ok(data_logger_init(&flash_logger, "flash",
				    &data_logger_bin_formatter), NULL);
	zassert_ok(data_logger_start(&flash_logger), NULL);
	zassert_ok(data_logger_write(&flash_logger, &dp), NULL);
	zassert_ok(data_logger_close(&flash_logger), NULL);

	zassert_ok(flash_read_frame(0, frame, sizeof(frame)),
		   "Reading frame 0 from the flight_log partition must succeed");

	const struct aurora_bin_frame_header *h =
		(const struct aurora_bin_frame_header *)frame;

	zassert_mem_equal(h->magic, AURORA_BIN_FRAME_MAGIC, 4,
			  "Frame magic must be \"AURF\"");
	zassert_equal(h->version, AURORA_BIN_VERSION,
		      "Frame version must match AURORA_BIN_VERSION");
	zassert_equal(h->seq, 0U, "First frame seq must be 0");
	zassert_equal(h->flight_id, 1ULL,
		      "The first flight on an erased ring must be flight 1");

	const struct aurora_bin_record *rec =
		(const struct aurora_bin_record *)(frame +
			sizeof(struct aurora_bin_frame_header));

	zassert_equal(rec->type, (uint8_t)AURORA_DATA_BARO, NULL);
	zassert_equal(rec->channel_count, 2, NULL);
	zassert_equal(rec->channels[0].val1, 23, NULL);
	zassert_equal(rec->channels[0].val2, 500000, NULL);
	zassert_equal(rec->channels[1].val1, 101325, NULL);
	zassert_equal(rec->channels[1].val2, 0, NULL);
}

/**
 * @brief Filling one frame and writing one extra record produces a second
 *        frame with seq=1 sharing the same flight_id.
 */
ZTEST(data_logger_flash, test_flash_seq_across_frames)
{
	const size_t records_per_frame =
		(BIN_FRAME_BYTES - sizeof(struct aurora_bin_frame_header)) /
		sizeof(struct aurora_bin_record);

	zassert_ok(data_logger_init(&flash_logger, "seq",
				    &data_logger_bin_formatter), NULL);
	zassert_ok(data_logger_start(&flash_logger), NULL);

	for (size_t i = 0; i < records_per_frame + 1; i++) {
		struct datapoint dp = {
			.timestamp_ns  = (uint64_t)(i + 1) * 100,
			.type          = AURORA_DATA_BARO,
			.channel_count = 2,
			.channels = {
				{.val1 = (int32_t)i, .val2 = 0},
				{.val1 = 100000, .val2 = 0},
			},
		};
		zassert_ok(data_logger_write(&flash_logger, &dp), NULL);
	}

	zassert_ok(data_logger_close(&flash_logger), NULL);

	uint8_t frame0[BIN_FRAME_BYTES];
	uint8_t frame1[BIN_FRAME_BYTES];

	zassert_ok(flash_read_frame(0, frame0, sizeof(frame0)), NULL);
	zassert_ok(flash_read_frame((off_t)BIN_FRAME_BYTES,
				    frame1, sizeof(frame1)), NULL);

	const struct aurora_bin_frame_header *h0 =
		(const struct aurora_bin_frame_header *)frame0;
	const struct aurora_bin_frame_header *h1 =
		(const struct aurora_bin_frame_header *)frame1;

	zassert_mem_equal(h0->magic, AURORA_BIN_FRAME_MAGIC, 4, NULL);
	zassert_mem_equal(h1->magic, AURORA_BIN_FRAME_MAGIC, 4, NULL);
	zassert_equal(h0->seq, 0U, "Frame 0 seq must be 0");
	zassert_equal(h1->seq, 1U, "Frame 1 seq must be 1");
	zassert_equal(h0->flight_id, h1->flight_id,
		      "Both frames must carry the same flight_id");
}

/**
 * @brief A second concurrent open of the flash backend is rejected with
 *        -EBUSY; reopening after close succeeds.
 */
ZTEST(data_logger_flash, test_flash_single_instance)
{
	static struct data_logger second;

	memset(&second, 0, sizeof(second));

	zassert_ok(data_logger_init(&flash_logger, "first",
				    &data_logger_bin_formatter), NULL);

	int rc = data_logger_init(&second, "second",
				  &data_logger_bin_formatter);

	zassert_equal(rc, -EBUSY,
		      "Second concurrent flash logger must fail with -EBUSY");

	zassert_ok(data_logger_close(&flash_logger), NULL);

	memset(&second, 0, sizeof(second));
	zassert_ok(data_logger_init(&second, "second",
				    &data_logger_bin_formatter),
		   "Reopen after close must succeed");
	zassert_ok(data_logger_close(&second), NULL);
}

/**
 * @brief Each flight gets the next flight_id after the highest on flash,
 *        whatever the uptime at arming.
 */
ZTEST(data_logger_flash, test_flash_flight_id_counts_up)
{
	uint8_t frame[BIN_FRAME_BYTES];
	const struct aurora_bin_frame_header *h =
		(const struct aurora_bin_frame_header *)frame;
	struct datapoint dp = {
		.timestamp_ns  = 1ULL,
		.type          = AURORA_DATA_BARO,
		.channel_count = 1,
		.channels = {{.val1 = 1, .val2 = 0}},
	};

	for (uint64_t want = 1; want <= 3; want++) {
		zassert_ok(data_logger_init(&flash_logger, "cnt",
					    &data_logger_bin_formatter), NULL);
		zassert_ok(data_logger_start(&flash_logger), NULL);
		zassert_ok(data_logger_write(&flash_logger, &dp), NULL);
		zassert_ok(data_logger_close(&flash_logger), NULL);
		memset(&flash_logger, 0, sizeof(flash_logger));

		zassert_ok(flash_read_frame(0, frame, sizeof(frame)), NULL);
		zassert_equal(h->flight_id, want, "flight %llu got id %llu",
			      (unsigned long long)want,
			      (unsigned long long)h->flight_id);
	}
}

/**
 * @brief BOOST and LANDED events are accepted by the flash backend.
 */
ZTEST(data_logger_flash, test_flash_event_hooks)
{
	zassert_ok(data_logger_init(&flash_logger, "ev",
				    &data_logger_bin_formatter), NULL);
	zassert_ok(data_logger_start(&flash_logger), NULL);

	zassert_ok(data_logger_event(&flash_logger, DLE_BOOST), NULL);
	zassert_ok(data_logger_event(&flash_logger, DLE_LANDED), NULL);

	zassert_ok(data_logger_close(&flash_logger), NULL);
}

#endif /* CONFIG_DATA_LOGGER_BIN && CONFIG_DATA_LOGGER_BIN_BACKEND_FLASH */

/* ================================================================== */
/*  Suite 6: filesystem backend -- per-boot log sessions              */
/* ================================================================== */

#if defined(CONFIG_DATA_LOGGER_BIN) && defined(CONFIG_DATA_LOGGER_BIN_BACKEND_FS)

#define BIN_FS_FRAME_BYTES ((size_t)CONFIG_DATA_LOGGER_BIN_FRAME_SIZE)

static struct data_logger fs_logger;

static void fs_clear_series(const char *name)
{
	for (int i = 0; i <= 4; i++) {
		char path[DATA_LOGGER_PATH_MAX];

		(void)snprintk(path, sizeof(path), "%s/%s_%d.bin",
			       CONFIG_DATA_LOGGER_BASE_PATH, name, i);
		(void)fs_unlink(path);
	}
}

static void fs_before(void *fixture)
{
	(void)fixture;
	memset(&fs_logger, 0, sizeof(fs_logger));
}

ZTEST_SUITE(data_logger_bin_fs, NULL, NULL, fs_before, NULL, NULL);

static int fs_read_header(const char *path, off_t off,
			  struct aurora_bin_frame_header *out)
{
	struct fs_file_t f;
	int rc;

	fs_file_t_init(&f);

	rc = fs_open(&f, path, FS_O_READ);
	if (rc != 0) {
		return rc;
	}

	rc = fs_seek(&f, off, FS_SEEK_SET);
	if (rc == 0) {
		ssize_t rd = fs_read(&f, out, sizeof(*out));

		rc = (rd == (ssize_t)sizeof(*out)) ? 0 : -EIO;
	}

	(void)fs_close(&f);

	return rc;
}

static off_t fs_file_size(const char *path)
{
	struct fs_dirent entry;
	int rc = fs_stat(path, &entry);

	return (rc == 0) ? (off_t)entry.size : (off_t)rc;
}

static void fs_write_one_frame(struct data_logger *logger)
{
	struct datapoint dp = {
		.timestamp_ns  = 1000ULL,
		.type          = AURORA_DATA_BARO,
		.channel_count = 2,
		.channels = {
			{.val1 = 23, .val2 = 500000},
			{.val1 = 101325, .val2 = 0},
		},
	};

	zassert_ok(data_logger_start(logger), NULL);
	zassert_ok(data_logger_write(logger, &dp), NULL);
	/* close() flushes, which commits the partially-filled frame. */
	zassert_ok(data_logger_close(logger), NULL);
}

/**
 * @brief A session that finds no log of its own starts at index 0.
 */
ZTEST(data_logger_bin_fs, test_bin_fs_first_log_is_index_0)
{
	char expect[DATA_LOGGER_PATH_MAX];

	fs_clear_series("s6a");

	zassert_ok(data_logger_init(&fs_logger, "s6a",
				    &data_logger_bin_formatter), NULL);

	(void)snprintk(expect, sizeof(expect), "%s/s6a_0.bin",
		       CONFIG_DATA_LOGGER_BASE_PATH);
	zassert_str_equal(fs_logger.path, expect,
			  "First log of a series must be index 0");

	zassert_ok(data_logger_close(&fs_logger), NULL);
}

/**
 * @brief A new session steps past the logs earlier sessions left behind.
 *
 * This is the reboot case: the previous run's file must not be reopened and
 * must not be touched.
 */
ZTEST(data_logger_bin_fs, test_bin_fs_new_session_skips_existing)
{
	char previous[DATA_LOGGER_PATH_MAX];
	char expect[DATA_LOGGER_PATH_MAX];
	off_t previous_size;

	fs_clear_series("s6b");

	/* Stand in for a log left by an earlier session. */
	(void)snprintk(previous, sizeof(previous), "%s/s6b_0.bin",
		       CONFIG_DATA_LOGGER_BASE_PATH);
	zassert_ok(data_logger_init(&fs_logger, "s6b",
				    &data_logger_bin_formatter), NULL);
	fs_write_one_frame(&fs_logger);
	zassert_equal(fs_file_size(previous), (off_t)BIN_FS_FRAME_BYTES, NULL);
	previous_size = fs_file_size(previous);

	/* A fresh boot clears the cookie; here the same effect comes from the
	 * probe running against a series whose index 0 is already taken.
	 */
	fs_clear_series("s6c");
	(void)snprintk(expect, sizeof(expect), "%s/s6c_1.bin",
		       CONFIG_DATA_LOGGER_BASE_PATH);
	{
		char occupied[DATA_LOGGER_PATH_MAX];
		struct fs_file_t f;

		(void)snprintk(occupied, sizeof(occupied), "%s/s6c_0.bin",
			       CONFIG_DATA_LOGGER_BASE_PATH);
		fs_file_t_init(&f);
		zassert_ok(fs_open(&f, occupied, FS_O_CREATE | FS_O_WRITE),
			   NULL);
		zassert_ok(fs_close(&f), NULL);
	}

	memset(&fs_logger, 0, sizeof(fs_logger));
	zassert_ok(data_logger_init(&fs_logger, "s6c",
				    &data_logger_bin_formatter), NULL);
	zassert_str_equal(fs_logger.path, expect,
			  "A new session must claim the next free index");
	zassert_ok(data_logger_close(&fs_logger), NULL);

	zassert_equal(fs_file_size(previous), previous_size,
		      "The earlier session's log must be left untouched");
}

/**
 * @brief Re-arming inside one session appends to the same file.
 *
 * The second arm must land in the same path, behind the frames the first one
 * wrote, and must carry the first arm's flight_id with a monotonic seq --
 * that pair is what makes convert.c read the whole session as one stream
 * instead of stopping at the seam.
 */
ZTEST(data_logger_bin_fs, test_bin_fs_rearm_appends_to_session)
{
	struct aurora_bin_frame_header first;
	struct aurora_bin_frame_header second;
	char path[DATA_LOGGER_PATH_MAX];

	fs_clear_series("s6d");

	zassert_ok(data_logger_init(&fs_logger, "s6d",
				    &data_logger_bin_formatter), NULL);
	strncpy(path, fs_logger.path, sizeof(path) - 1);
	path[sizeof(path) - 1] = '\0';
	fs_write_one_frame(&fs_logger);

	zassert_equal(fs_file_size(path), (off_t)BIN_FS_FRAME_BYTES, NULL);

	/* Re-arm. */
	memset(&fs_logger, 0, sizeof(fs_logger));
	zassert_ok(data_logger_init(&fs_logger, "s6d",
				    &data_logger_bin_formatter), NULL);
	zassert_str_equal(fs_logger.path, path,
			  "Re-arming must reuse the session's file");
	fs_write_one_frame(&fs_logger);

	zassert_equal(fs_file_size(path), (off_t)(2 * BIN_FS_FRAME_BYTES),
		      "The second arm must append a frame, not rewrite one");

	zassert_ok(fs_read_header(path, 0, &first), NULL);
	zassert_ok(fs_read_header(path, (off_t)BIN_FS_FRAME_BYTES, &second),
		   NULL);

	zassert_mem_equal(second.magic, AURORA_BIN_FRAME_MAGIC,
			  sizeof(second.magic), NULL);
	zassert_equal(second.flight_id, first.flight_id,
		      "flight_id must survive the seam");
	zassert_equal(second.seq, first.seq + 1U,
		      "seq must stay monotonic across the seam");
}

/**
 * @brief Metadata takes a flagged frame of its own, in the seq sequence.
 */
ZTEST(data_logger_bin_fs, test_bin_fs_meta_frame)
{
	struct aurora_bin_frame_header meta;
	struct aurora_bin_frame_header data;
	char path[DATA_LOGGER_PATH_MAX];
	char text[16];
	struct fs_file_t f;

	fs_clear_series("s6e");

	zassert_ok(data_logger_init(&fs_logger, "s6e",
				    &data_logger_bin_formatter), NULL);
	strncpy(path, fs_logger.path, sizeof(path) - 1);
	path[sizeof(path) - 1] = '\0';
	zassert_ok(data_logger_write_meta(&fs_logger, "fw=1.2.3\n"), NULL);
	fs_write_one_frame(&fs_logger);

	zassert_equal(fs_file_size(path), (off_t)(2 * BIN_FS_FRAME_BYTES),
		      NULL);
	zassert_ok(fs_read_header(path, 0, &meta), NULL);
	zassert_ok(fs_read_header(path, (off_t)BIN_FS_FRAME_BYTES, &data),
		   NULL);

	zassert_equal(meta.flags, AURORA_BIN_FRAME_FLAG_META, NULL);
	zassert_equal(data.flags, 0, "Record frames must not be flagged");
	zassert_equal(data.seq, meta.seq + 1U, NULL);
	zassert_equal(data.flight_id, meta.flight_id, NULL);

	fs_file_t_init(&f);
	zassert_ok(fs_open(&f, path, FS_O_READ), NULL);
	zassert_ok(fs_seek(&f, sizeof(meta), FS_SEEK_SET), NULL);
	zassert_equal(fs_read(&f, text, sizeof(text)), (ssize_t)sizeof(text),
		      NULL);
	(void)fs_close(&f);
	zassert_str_equal(text, "fw=1.2.3\n", NULL);
}

#endif /* CONFIG_DATA_LOGGER_BIN && CONFIG_DATA_LOGGER_BIN_BACKEND_FS */
