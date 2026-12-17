/**
 * @file fmt_influx.c
 * @brief InfluxDB Line Protocol formatter backend for the Aurora data logger.
 *
 * Each datapoint is written as one InfluxDB line:
 *
 *   [measurement,type=name field=<val[,field=val...] timestamp_ns
 *
 * Example:
 *   telemetry,type=baro temp=23.500000,pres=101325.000000 1700000000000
 *
 * There is no header row; the measurement name is taken from
 * CONFIG_DATA_LOGGER_INFLUX_MEASUREMENT (default: "telemetry").
 *
 * Datapoints that carry a state machine state get it as a tag, and state
 * machine audit entries are lines of their own:
 *   telemetry,type=accel,state=BOOST x=...,y=...,z=... 1700000000000
 *   telemetry,type=sm_audit,state=BOOST kind="transition",from="ARMED",to="BOOST",seq=7i 1700000000000
 *   telemetry,type=sm_audit,state=IDLE kind="event",event="RBF removed",seq=2i 1700000000000
 *
 * Field names per sensor group:
 *   baro      → temp, pres
 *   accel → x, y, z
 *   gyro  → x, y, z
 *   mag   → x, y, z
 *
 * Copyright (c) 2026 Auxspace e.V.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <inttypes.h>

#include <zephyr/kernel.h>
#include <zephyr/fs/fs.h>
#include <zephyr/logging/log.h>

#include <aurora/lib/data_logger.h>

LOG_MODULE_DECLARE(data_logger, CONFIG_DATA_LOGGER_LOG_LEVEL);

/* -------------------------------------------------------------------------- */
/*  Field-name table                                                          */
/* -------------------------------------------------------------------------- */

static const char *field_names_for(enum aurora_data type, int channel)
{
	static const char *const baro_fields[]  = {"temp",
						   "pres", NULL};
	static const char *const xyz_fields[]   = {"x", "y", "z"};
	static const char *const kin_fields[]   = {"accel", "accel_vert",
						   NULL};
	static const char *const pose_fields[]  = {"velocity", "altitude",
						   NULL};
	static const char *const or_fields[]  = {"yaw", "pitch", "roll"};
	static const char *const vbat_fields[]  = {"voltage"};

	switch (type) {
	case AURORA_DATA_BARO:
		return (channel < 2) ? baro_fields[channel] : "unknown";
	case AURORA_DATA_IMU_ACCEL:
	case AURORA_DATA_IMU_GYRO:
	case AURORA_DATA_IMU_MAG:
		return (channel < 3) ? xyz_fields[channel] : "unknown";
	case AURORA_DATA_SM_KINEMATICS:
		return (channel < 3) ? kin_fields[channel] : "unknown";
	case AURORA_DATA_SM_POSE:
		return (channel < 2) ? pose_fields[channel] : "unknown";
	case AURORA_DATA_ORIENTATION:
		return (channel < 3) ? or_fields[channel] : "unknown";
	case AURORA_DATA_VBAT:
		return (channel < 1) ? vbat_fields[channel] : "unknown";
	default:
		return "unknown";
	}
}

/* -------------------------------------------------------------------------- */
/*  Private context                                                           */
/* -------------------------------------------------------------------------- */

static char influx_write_buf[CONFIG_DATA_LOGGER_INFLUX_BUF_SIZE];

struct influx_ctx {
	struct fs_file_t file;
	char *buf;
	size_t used;
};

/* -------------------------------------------------------------------------- */
/*  Formatter callbacks                                                       */
/* -------------------------------------------------------------------------- */

static int influx_init(struct data_logger *logger, const char *path)
{
	struct influx_ctx *ctx = k_malloc(sizeof(*ctx));

	if (!ctx)
		return -ENOMEM;

	fs_file_t_init(&ctx->file);
	ctx->buf = influx_write_buf;
	ctx->used = 0;

	int rc = fs_open(&ctx->file, path,
			 FS_O_CREATE | FS_O_WRITE | FS_O_TRUNC);

	if (rc != 0) {
		LOG_ERR("failed to open %s (%d)", path, rc);
		k_free(ctx);
		return rc;
	}

	logger->ctx = ctx;
	return 0;
}

static int influx_write_header(struct data_logger *logger)
{
	/* InfluxDB line protocol has no header */
	(void)logger;
	return 0;
}

/* Copy @p text into @p dst as a line-protocol string field value: quoted,
 * with quotes and backslashes escaped.
 */
static int influx_quote(char *dst, size_t dst_size, const char *text)
{
	size_t o = 0;

	if (dst_size < 3) {
		return -ENOMEM;
	}
	dst[o++] = '"';
	for (; *text != '\0'; text++) {
		if (o + 3 >= dst_size) {
			return -ENOMEM;
		}
		if (*text == '"' || *text == '\\') {
			dst[o++] = '\\';
		}
		dst[o++] = *text;
	}
	dst[o++] = '"';
	dst[o] = '\0';
	return (int)o;
}

/* Fields of an AURORA_DATA_SM_AUDIT line. */
static int influx_format_sm_audit(char *dst, size_t dst_size,
				  const struct dl_sm_audit *a)
{
	char from[24];
	char to[24];
	char quoted[80];
	int n;

	if (a->kind == DL_SM_AUDIT_TRANSITION) {
		(void)data_logger_sm_state_fmt(from, sizeof(from), a->from);
		(void)data_logger_sm_state_fmt(to, sizeof(to), a->to);
		n = snprintf(dst, dst_size,
			     "kind=\"transition\",from=\"%s\",to=\"%s\",seq=%ui",
			     from, to, (unsigned int)a->seq);
	} else {
		const char *text = data_logger_sm_event_name(a->event);

		if (text == NULL) {
			(void)snprintf(to, sizeof(to), "event %u",
				       (unsigned int)a->event);
			text = to;
		}
		if (influx_quote(quoted, sizeof(quoted), text) < 0) {
			return -ENOMEM;
		}
		n = snprintf(dst, dst_size, "kind=\"event\",event=%s,seq=%ui",
			     quoted, (unsigned int)a->seq);
	}

	return (n < 0 || n >= (int)dst_size) ? -ENOMEM : n;
}

static int influx_format_line(char *dst, size_t dst_size,
			      const struct datapoint *dp)
{
	int offset = 0;
	int n;

	/* measurement,type=<name> */
	n = snprintf(dst + offset, dst_size - offset,
		     "%s,type=%s",
		     CONFIG_DATA_LOGGER_INFLUX_MEASUREMENT,
		     data_logger_type_name(dp->type));
	if (n < 0 || n >= (int)(dst_size - offset)) {
		return -ENOMEM;
	}
	offset += n;

	/* ,state=<name> */
	if (dp->flags & DP_FLAG_SM_STATE) {
		char state[24];

		(void)data_logger_sm_state_fmt(state, sizeof(state),
					       dp->sm_state);
		n = snprintf(dst + offset, dst_size - offset, ",state=%s",
			     state);
		if (n < 0 || n >= (int)(dst_size - offset)) {
			return -ENOMEM;
		}
		offset += n;
	}

	if (offset + 1 >= (int)dst_size) {
		return -ENOMEM;
	}
	dst[offset++] = ' ';
	dst[offset] = '\0';

	if (dp->type == AURORA_DATA_SM_AUDIT) {
		n = influx_format_sm_audit(dst + offset, dst_size - offset,
					   &dp->sm_audit);
		if (n < 0) {
			return n;
		}
		offset += n;
	}

	/* fields: name=val1.val2 (comma-separated, six decimal places).
	 * An audit line has channel_count 0.
	 */
	for (int i = 0; i < dp->channel_count && i < DP_MAX_CHANNELS; i++) {
		const struct sensor_value *sv = &dp->channels[i];
		const char *fname = field_names_for(dp->type, i);
		int32_t v1 = sv->val1;
		int32_t v2 = sv->val2;

		if (v1 < 0 || v2 < 0) {
			n = snprintf(dst + offset, dst_size - offset,
				     "%s%s=-%d.%06d",
				     i > 0 ? "," : "",
				     fname, -v1, -v2);
		} else {
			n = snprintf(dst + offset, dst_size - offset,
				     "%s%s=%d.%06d",
				     i > 0 ? "," : "",
				     fname, v1, v2);
		}

		if (n < 0 || n >= (int)(dst_size - offset)) {
			return -ENOMEM;
		}

		offset += n;
	}

	/* timestamp in nanoseconds */
	n = snprintf(dst + offset, dst_size - offset,
		     " %" PRIu64 "\n", dp->timestamp_ns);
	if (n < 0 || n >= (int)(dst_size - offset)) {
		return -ENOMEM;
	}
	offset += n;

	return offset;
}

static int influx_write_datapoint(struct data_logger *logger,
				  const struct datapoint *dp)
{
	struct influx_ctx *ctx = logger->ctx;
	char line[256];

	int len = influx_format_line(line, sizeof(line), dp);

	if (len < 0) {
		LOG_WRN("influx line truncated for type %s",
			data_logger_type_name(dp->type));
		return len;
	}

	/* Flush the RAM buffer to disk if the new line would not fit */
	if (ctx->used + len > CONFIG_DATA_LOGGER_INFLUX_BUF_SIZE) {
		ssize_t wr = fs_write(&ctx->file, ctx->buf, ctx->used);

		if (wr < 0) {
			return (int)wr;
		}
		ctx->used = 0;
	}

	/* If a single line exceeds the entire buffer, write it directly */
	if (len > (int)CONFIG_DATA_LOGGER_INFLUX_BUF_SIZE) {
		ssize_t wr = fs_write(&ctx->file, line, len);

		return wr < 0 ? (int)wr : 0;
	}

	memcpy(ctx->buf + ctx->used, line, len);
	ctx->used += len;
	return 0;
}

static int influx_flush(struct data_logger *logger)
{
	struct influx_ctx *ctx = logger->ctx;

	if (ctx->used > 0) {
		ssize_t wr = fs_write(&ctx->file, ctx->buf, ctx->used);

		if (wr < 0) {
			return (int)wr;
		}
		ctx->used = 0;
	}

	return fs_sync(&ctx->file);
}

static int influx_close(struct data_logger *logger)
{
	struct influx_ctx *ctx = logger->ctx;

	/* Drain remaining buffered data before closing */
	if (ctx->used > 0) {
		fs_write(&ctx->file, ctx->buf, ctx->used);
		ctx->used = 0;
	}

	int rc = fs_close(&ctx->file);

	k_free(ctx);
	logger->ctx = NULL;

	return rc;
}

/* -------------------------------------------------------------------------- */
/*  Exported formatter                                                        */
/* -------------------------------------------------------------------------- */

const struct data_logger_formatter data_logger_influx_formatter = {
	.init            = influx_init,
	.write_header    = influx_write_header,
	.write_datapoint = influx_write_datapoint,
	.flush           = influx_flush,
	.close           = influx_close,
	.file_ext        = "influx",
	.name            = "influx",
};
