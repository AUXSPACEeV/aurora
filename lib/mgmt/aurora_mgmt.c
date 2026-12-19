/**
 * @file aurora_mgmt.c
 * @brief "aurora" MCUmgr group: state machine status and flight thresholds.
 *
 * The SMP counterpart of the "state_machine status" and "state_machine
 * config" shell commands, for ground tools that should not have to scrape
 * shell output.  The threshold commands go through the same field table
 * (lib/state/state_config.c) as the shell, so names, units and limits are
 * defined in one place.
 *
 * Copyright (c) 2026 Auxspace e.V.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <string.h>

#include <zcbor_common.h>
#include <zcbor_decode.h>
#include <zcbor_encode.h>
#include <zephyr/logging/log.h>
#include <zephyr/mgmt/mcumgr/mgmt/handlers.h>
#include <zephyr/mgmt/mcumgr/mgmt/mgmt.h>
#include <zephyr/mgmt/mcumgr/smp/smp.h>
#include <zephyr/sys/util.h>

#include <mgmt/mcumgr/util/zcbor_bulk.h>

#include <aurora/lib/mgmt.h>
#include <aurora/lib/state/config.h>
#include <aurora/lib/state/state.h>

#if defined(CONFIG_AURORA_STATE_MACHINE_IMAGE_GATE)
#include <aurora/lib/state/image.h>
#endif /* CONFIG_AURORA_STATE_MACHINE_IMAGE_GATE */

#include "aurora_mgmt_internal.h"

LOG_MODULE_DECLARE(aurora_mgmt, CONFIG_AURORA_MGMT_LOG_LEVEL);

/** Longest threshold or state name, NUL included. */
#define NAME_MAX_LEN 16

/** Longest unit or description string. */
#define TEXT_MAX_LEN 64

/** Field indexes are tracked in a 32-bit mask. */
#define MAX_FIELDS 32

/*-----------------------------------------------------------
 * Helpers
 *----------------------------------------------------------*/

/** @brief A decoded thresholds write, before anything is applied. */
struct th_request {
	int32_t value[MAX_FIELDS]; /**< Requested value per field index. */
	uint32_t given;            /**< Bit i set: field i was in the request. */
	bool unknown;              /**< A name matched no field. */
	char unknown_name[NAME_MAX_LEN]; /**< First such name, truncated. */
};

/**
 * @brief zcbor decoder for the "values" map of a thresholds write.
 *
 * Collects the request instead of applying it, so a bad entry anywhere in
 * the map rejects the whole write.  An unknown name is recorded rather than
 * failing the decode, so the response can name it.
 */
static bool values_decode(zcbor_state_t *zsd, void *arg)
{
	struct th_request *req = arg;
	const struct sm_config_field *fields;
	size_t count;

	/* Base of the field table */
	fields = sm_config_fields(&count);

	if (!zcbor_map_start_decode(zsd)) {
		return false;
	}

	while (!zcbor_array_at_end(zsd)) {
		const struct sm_config_field *field = NULL;
		struct zcbor_string key;
		char name[NAME_MAX_LEN];
		int32_t value;

		/* A non-string name or non-integer value fails the decode */
		if (!zcbor_tstr_decode(zsd, &key) ||
		    !zcbor_int32_decode(zsd, &value)) {
			return false;
		}

		/* CBOR strings are not NUL-terminated */
		if (key.len < sizeof(name)) {
			memcpy(name, key.value, key.len);
			name[key.len] = '\0';
			field = sm_config_field_find(name);
		}

		/* Keep decoding past an unknown name, so the map is consumed
		 * cleanly.
		 * Only the first one is reported.
		 */
		if (field == NULL) {
			if (!req->unknown) {
				size_t len = MIN(key.len, sizeof(req->unknown_name) - 1);

				memcpy(req->unknown_name, key.value, len);
				req->unknown_name[len] = '\0';
				req->unknown = true;
			}
			continue;
		}

		size_t i = field - fields;

		/* @c given is a 32-bit mask. */
		if (i >= MAX_FIELDS) {
			return false;
		}

		/* When a name is given twice the last value wins */
		req->value[i] = value;
		req->given |= BIT(i);
	}

	return zcbor_map_end_decode(zsd);
}

/** @brief Encode "values": {NAME: value, ...} for @p cfg. */
static bool values_encode(zcbor_state_t *zse, const struct sm_thresholds *cfg)
{
	const struct sm_config_field *fields;
	size_t count;
	bool ok;

	fields = sm_config_fields(&count);

	ok = zcbor_tstr_put_lit(zse, "values") &&
	     zcbor_map_start_encode(zse, count);

	for (size_t i = 0; ok && i < count; i++) {
		ok = zcbor_tstr_put_term(zse, fields[i].name, NAME_MAX_LEN) &&
		     zcbor_int32_put(zse, sm_config_field_get(cfg, &fields[i]));
	}

	return ok && zcbor_map_end_encode(zse, count);
}

/** @brief Respond with a group error that names the offending field. */
static int field_error(zcbor_state_t *zse, enum aurora_mgmt_err err,
		       const char *name)
{
	bool ok = smp_add_cmd_err(zse, AURORA_MGMT_GROUP_ID, err) &&
		  zcbor_tstr_put_lit(zse, "field") &&
		  zcbor_tstr_put_term(zse, name, NAME_MAX_LEN);

	return ok ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
}

/*-----------------------------------------------------------
 * Handlers
 *----------------------------------------------------------*/

/** @brief state (read): where the state machine is and what it allows. */
static int state_read(struct smp_streamer *ctxt)
{
	zcbor_state_t *zse = ctxt->writer->zs;
	enum sm_state state = sm_get_state();
	bool ok;

	ok = zcbor_tstr_put_lit(zse, "state") &&
	     zcbor_tstr_put_term(zse, sm_state_str(state), NAME_MAX_LEN) &&
	     zcbor_tstr_put_lit(zse, "state_id") &&
	     zcbor_uint32_put(zse, (uint32_t)state) &&
	     zcbor_tstr_put_lit(zse, "type") &&
	     zcbor_uint32_put(zse, (uint32_t)sm_get_type()) &&
	     zcbor_tstr_put_lit(zse, "in_flight") &&
	     zcbor_bool_put(zse, sm_inflight()) &&
	     zcbor_tstr_put_lit(zse, "writable") &&
	     zcbor_bool_put(zse, aurora_mgmt_writable());

#if defined(CONFIG_AURORA_STATE_MACHINE_IMAGE_GATE)
	/* Anything but "confirmed" keeps the machine from arming. */
	ok = ok && zcbor_tstr_put_lit(zse, "image") &&
	     zcbor_tstr_put_term(zse, sm_image_status_str(sm_image_status()), NAME_MAX_LEN);
#endif /* CONFIG_AURORA_STATE_MACHINE_IMAGE_GATE */

	return ok ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
}

/** @brief thresholds (read): the set the state machine is running with. */
static int thresholds_read(struct smp_streamer *ctxt)
{
	struct sm_thresholds cur;

	sm_backend_get_thresholds(&cur);

	return values_encode(ctxt->writer->zs, &cur) ? MGMT_ERR_EOK
						     : MGMT_ERR_EMSGSIZE;
}

/**
 * @brief thresholds (write): validate, apply and (by default) save.
 *
 * Mirrors the shell's apply-then-save: applying first means a board
 * without a threshold store still flies the new set this session, which
 * the response reports as "saved": false.
 */
static int thresholds_write(struct smp_streamer *ctxt)
{
	zcbor_state_t *zse = ctxt->writer->zs;
	zcbor_state_t *zsd = ctxt->reader->zs;
	const struct sm_config_field *fields;
	struct th_request req = { 0 };
	struct sm_thresholds cfg;
	bool defaults = false;
	bool save = true;
	bool saved = false;
	size_t decoded;
	size_t count;
	int rc;

	/* All three keys are optional.
	 * Top-level keys not listed here are ignored.
	 */
	struct zcbor_map_decode_key_val decode[] = {
		ZCBOR_MAP_DECODE_KEY_DECODER("values", values_decode, &req),
		ZCBOR_MAP_DECODE_KEY_DECODER("defaults", zcbor_bool_decode, &defaults),
		ZCBOR_MAP_DECODE_KEY_DECODER("save", zcbor_bool_decode, &save),
	};

	if (zcbor_map_decode_bulk(zsd, decode, ARRAY_SIZE(decode), &decoded) != 0) {
		return MGMT_ERR_EINVAL;
	}

	/* Nothing to do is a client bug, not a silent success. */
	if (!defaults &&
	    !zcbor_map_decode_bulk_key_found(decode, ARRAY_SIZE(decode), "values")) {
		return MGMT_ERR_EINVAL;
	}

	/* Every check up to sm_set_thresholds() works on the local copy, so
	 * a rejected write leaves the running thresholds untouched.
	 */
	if (req.unknown) {
		return field_error(zse, AURORA_MGMT_ERR_FIELD_UNKNOWN,
				   req.unknown_name);
	}

	/* Starting point to apply the requested values on top of */
	if (defaults) {
		sm_config_defaults(&cfg);
	} else {
		sm_backend_get_thresholds(&cfg);
	}

	/* Only fields in the request.
	 * Each is range-checked against the table's min and max.
	 */
	fields = sm_config_fields(&count);
	for (size_t i = 0; i < count && i < MAX_FIELDS; i++) {
		if ((req.given & BIT(i)) &&
		    sm_config_field_set(&cfg, &fields[i], req.value[i]) != 0) {
			return field_error(zse, AURORA_MGMT_ERR_FIELD_RANGE,
					   fields[i].name);
		}
	}

	/* From here on the new set of thresholds is live. */
	rc = sm_set_thresholds(&cfg);
	if (rc == -EBUSY) {
		/* The flight lock lets writes through after landing too, but
		 * the thresholds may only change in IDLE.
		 */
		return MGMT_ERR_EBADSTATE;
	}
	if (rc) {
		return MGMT_ERR_EUNKNOWN;
	}

	/* -ENOTSUP: the board has no threshold store.
	 * This is not an error! The response says "saved": false.
	 */
	if (save) {
		rc = sm_config_save(&cfg);
		if (rc == 0) {
			saved = true;
		} else if (rc != -ENOTSUP) {
			/* The set stays applied; it is only lost on reboot. */
			LOG_ERR("thresholds applied, but saving failed (%d)", rc);
			return smp_add_cmd_err(zse, AURORA_MGMT_GROUP_ID,
					       AURORA_MGMT_ERR_STORE_FAILED)
				       ? MGMT_ERR_EOK
				       : MGMT_ERR_EMSGSIZE;
		}
	}

	LOG_INF("thresholds %s via SMP", saved ? "applied and saved" : "applied");

	/* Return the full running set, so the client needs no read-back. */
	return values_encode(zse, &cfg) &&
	       zcbor_tstr_put_lit(zse, "saved") &&
	       zcbor_bool_put(zse, saved)
		       ? MGMT_ERR_EOK
		       : MGMT_ERR_EMSGSIZE;
}

/** @brief threshold_info (read): name, unit, description and limits. */
static int threshold_info_read(struct smp_streamer *ctxt)
{
	zcbor_state_t *zse = ctxt->writer->zs;
	const struct sm_config_field *fields;
	struct sm_thresholds def;
	size_t count;
	bool ok;

	fields = sm_config_fields(&count);
	sm_config_defaults(&def);

	/* The count arguments are size hints for zcbor (used when
	 * ZCBOR_CANONICAL is set), not limits.
	 */
	ok = zcbor_tstr_put_lit(zse, "fields") &&
	     zcbor_list_start_encode(zse, count);

	/* One map per field, in table order. Any put fails once the
	 * response buffer is full (ca. 1 KiB in total, so
	 * MCUMGR_TRANSPORT_NETBUF_SIZE >= 1536), which ends the loop.
	 */
	for (size_t i = 0; ok && i < count; i++) {
		const struct sm_config_field *f = &fields[i];

		ok = zcbor_map_start_encode(zse, 6) &&
		     zcbor_tstr_put_lit(zse, "name") &&
		     zcbor_tstr_put_term(zse, f->name, NAME_MAX_LEN) &&
		     zcbor_tstr_put_lit(zse, "unit") &&
		     zcbor_tstr_put_term(zse, f->unit, TEXT_MAX_LEN) &&
		     zcbor_tstr_put_lit(zse, "desc") &&
		     zcbor_tstr_put_term(zse, f->desc, TEXT_MAX_LEN) &&
		     zcbor_tstr_put_lit(zse, "min") &&
		     zcbor_int32_put(zse, f->min) &&
		     zcbor_tstr_put_lit(zse, "max") &&
		     zcbor_int32_put(zse, f->max) &&
		     zcbor_tstr_put_lit(zse, "default") &&
		     zcbor_int32_put(zse, sm_config_field_get(&def, f)) &&
		     zcbor_map_end_encode(zse, 6);
	}

	ok = ok && zcbor_list_end_encode(zse, count);

	return ok ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
}

/*-----------------------------------------------------------
 * Registration
 *----------------------------------------------------------*/

#if defined(CONFIG_MCUMGR_SMP_SUPPORT_ORIGINAL_PROTOCOL)
/** @brief Map group errors to legacy codes for SMP version 1 clients. */
static int aurora_mgmt_translate_error_code(uint16_t err)
{
	switch (err) {
	case AURORA_MGMT_ERR_FIELD_UNKNOWN:
		return MGMT_ERR_ENOENT;
	case AURORA_MGMT_ERR_FIELD_RANGE:
	case AURORA_MGMT_ERR_IMAGE_WRONG_BOARD:
	case AURORA_MGMT_ERR_IMAGE_NO_BOARD_ID:
		return MGMT_ERR_EINVAL;
	case AURORA_MGMT_ERR_STORE_FAILED:
	case AURORA_MGMT_ERR_UNKNOWN:
	default:
		return MGMT_ERR_EUNKNOWN;
	}
}
#endif

static const struct mgmt_handler aurora_mgmt_handlers[] = {
	[AURORA_MGMT_ID_STATE] = {
		.mh_read = state_read,
		.mh_write = NULL,
	},
	[AURORA_MGMT_ID_THRESHOLDS] = {
		.mh_read = thresholds_read,
		.mh_write = thresholds_write,
	},
	[AURORA_MGMT_ID_THRESHOLD_INFO] = {
		.mh_read = threshold_info_read,
		.mh_write = NULL,
	},
#if defined(CONFIG_AURORA_MGMT_SENSORS)
	[AURORA_MGMT_ID_SENSORS] = {
		.mh_read = aurora_mgmt_sensors_read,
		.mh_write = NULL,
	},
#endif
#if defined(CONFIG_AURORA_MGMT_FILES)
	[AURORA_MGMT_ID_FILES] = {
		.mh_read = aurora_mgmt_files_read,
		.mh_write = NULL,
	},
#endif
};

static struct mgmt_group aurora_mgmt_group = {
	.mg_handlers = aurora_mgmt_handlers,
	.mg_handlers_count = ARRAY_SIZE(aurora_mgmt_handlers),
	.mg_group_id = AURORA_MGMT_GROUP_ID,
#if defined(CONFIG_MCUMGR_SMP_SUPPORT_ORIGINAL_PROTOCOL)
	.mg_translate_error = aurora_mgmt_translate_error_code,
#endif
#if defined(CONFIG_MCUMGR_GRP_ENUM_DETAILS_NAME)
	.mg_group_name = "aurora",
#endif
};

static void aurora_mgmt_register_group(void)
{
	mgmt_register_group(&aurora_mgmt_group);
}

MCUMGR_HANDLER_DEFINE(aurora_mgmt, aurora_mgmt_register_group);
