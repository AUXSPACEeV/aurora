/**
 * @file main.c
 * @brief Tests for the aurora MCUmgr group and the SMP flight lock.
 *
 * Every test goes through the real SMP stack: requests are encoded with
 * zcbor, sent through the dummy transport and the responses decoded again,
 * so the wire format a ground tool sees is what is checked.
 *
 * Copyright (c) 2026 Auxspace e.V.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <math.h>
#include <string.h>

#include <zcbor_decode.h>
#include <zcbor_encode.h>
#include <zephyr/fs/fs.h>
/* os_mgmt.h uses BIT() without including it. */
#include <zephyr/sys/util.h>
#include <zephyr/mgmt/mcumgr/grp/os_mgmt/os_mgmt.h>
#include <zephyr/mgmt/mcumgr/grp/fs_mgmt/fs_mgmt.h>
#include <zephyr/mgmt/mcumgr/mgmt/mgmt.h>
#include <zephyr/mgmt/mcumgr/smp/smp.h>
#include <zephyr/mgmt/mcumgr/transport/smp_dummy.h>
#include <zephyr/net_buf.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>
#include <zephyr/ztest.h>

#include <aurora/lib/baro.h>
#include <aurora/lib/imu.h>
#include <aurora/lib/mgmt.h>
#include <aurora/lib/state/config.h>
#include <aurora/lib/state/state.h>
#include <aurora/lib/vbat.h>

#include <zephyr/dfu/mcuboot.h>
#include <zephyr/mgmt/mcumgr/grp/img_mgmt/img_mgmt.h>
#include <zephyr/storage/flash_map.h>
#include <bootutil/bootutil_public.h>
#include <aurora/lib/state/image.h>

#define SMP_HDR_LEN        8
#define SMP_VERSION_2      1
#define SMP_WAIT_S         3
#define NO_FLAG            -1

/*-----------------------------------------------------------
 * SMP plumbing
 *----------------------------------------------------------*/

/** @brief Everything a test looks at in a response. */
struct rsp {
	uint8_t op;

	bool has_rc;
	int32_t rc;

	bool has_err;
	uint32_t err_group;
	uint32_t err_rc;

	char field[16];

	bool has_saved;
	bool saved;

	char state[16];
	bool has_image;
	char image[16];
	bool has_writable;
	bool writable;
	bool in_flight;

	struct sm_thresholds values;
	size_t n_values;

	size_t n_fields;
	int32_t t_m_default;

	bool has_echo;

	/* sensors: every number in thousandths, nulls counted in n_nil */
	int64_t uptime_ms;
	bool has_imu, has_baro, has_flight, has_vbat;
	int64_t imu_age, accel[3], gyro[3];
	int64_t baro_age, pressure, temperature;
	int64_t flight_age, altitude, velocity, acceleration, accel_vert;
	int64_t orientation[3];
	bool calibrated;
	int64_t vbat_age, voltage;
	size_t n_nil;

	/* files */
	size_t n_dirs;
	char dirs[4][24];
	size_t n_files;
	char names[64][48];
	uint64_t sizes[64];
	bool has_next;
	uint32_t next;

	/* fs_mgmt */
	bool has_off, has_len;
	uint64_t off, len;
	size_t data_len;
	uint8_t data[2048];
	uint32_t crc;
};

static uint8_t seq;

static bool key_is(const struct zcbor_string *key, const char *lit)
{
	return key->len == strlen(lit) && memcmp(key->value, lit, key->len) == 0;
}

static void copy_tstr(char *dst, size_t size, const struct zcbor_string *s)
{
	size_t len = MIN(s->len, size - 1);

	memcpy(dst, s->value, len);
	dst[len] = '\0';
}

static bool decode_err(zcbor_state_t *zsd, struct rsp *r)
{
	bool ok = zcbor_map_start_decode(zsd);

	while (ok && !zcbor_array_at_end(zsd)) {
		struct zcbor_string key;

		ok = zcbor_tstr_decode(zsd, &key);
		if (ok && key_is(&key, "group")) {
			ok = zcbor_uint32_decode(zsd, &r->err_group);
		} else if (ok && key_is(&key, "rc")) {
			ok = zcbor_uint32_decode(zsd, &r->err_rc);
		} else if (ok) {
			ok = zcbor_any_skip(zsd, NULL);
		}
	}

	r->has_err = ok;
	return ok && zcbor_map_end_decode(zsd);
}

static bool decode_values(zcbor_state_t *zsd, struct rsp *r)
{
	bool ok = zcbor_map_start_decode(zsd);

	while (ok && !zcbor_array_at_end(zsd)) {
		const struct sm_config_field *f;
		struct zcbor_string key;
		char name[16];
		int32_t v;

		ok = zcbor_tstr_decode(zsd, &key) && zcbor_int32_decode(zsd, &v);
		if (!ok) {
			break;
		}

		copy_tstr(name, sizeof(name), &key);
		f = sm_config_field_find(name);
		zassert_not_null(f, "response names unknown field %s", name);
		zassert_ok(sm_config_field_set(&r->values, f, v));
		r->n_values++;
	}

	return ok && zcbor_map_end_decode(zsd);
}

static bool decode_fields(zcbor_state_t *zsd, struct rsp *r)
{
	bool ok = zcbor_list_start_decode(zsd);

	while (ok && !zcbor_array_at_end(zsd)) {
		size_t keys = 0;
		bool is_t_m = false;
		int32_t dflt = 0;

		ok = zcbor_map_start_decode(zsd);
		while (ok && !zcbor_array_at_end(zsd)) {
			struct zcbor_string key, s;

			ok = zcbor_tstr_decode(zsd, &key);
			if (!ok) {
				break;
			}
			keys++;
			if (key_is(&key, "name")) {
				ok = zcbor_tstr_decode(zsd, &s);
				is_t_m = ok && s.len == 3 && memcmp(s.value, "T_M", 3) == 0;
			} else if (key_is(&key, "default")) {
				ok = zcbor_int32_decode(zsd, &dflt);
			} else {
				ok = zcbor_any_skip(zsd, NULL);
			}
		}
		ok = ok && zcbor_map_end_decode(zsd);

		zassert_equal(keys, 6, "field entry has %zu keys, expected 6", keys);
		if (is_t_m) {
			r->t_m_default = dflt;
		}
		r->n_fields++;
	}

	return ok && zcbor_list_end_decode(zsd);
}

/** @brief A number in a sensors map: an int, or null (counted). */
static bool decode_num(zcbor_state_t *zsd, int64_t *dst, struct rsp *r)
{
	if (zsd->payload < zsd->payload_end && *zsd->payload == 0xf6) {
		r->n_nil++;
		return zcbor_nil_expect(zsd, NULL);
	}

	return zcbor_int64_decode(zsd, dst);
}

/** @brief One key of a sensors map: a number, or a list of @c n numbers. */
struct num_key {
	const char *key;
	int64_t *dst;
	size_t n; /* 0 = plain number */
};

static bool decode_nums(zcbor_state_t *zsd, struct rsp *r,
			const struct num_key *keys, size_t n_keys)
{
	bool ok = zcbor_map_start_decode(zsd);

	while (ok && !zcbor_array_at_end(zsd)) {
		const struct num_key *k = NULL;
		struct zcbor_string key;

		ok = zcbor_tstr_decode(zsd, &key);
		for (size_t i = 0; ok && i < n_keys; i++) {
			if (key_is(&key, keys[i].key)) {
				k = &keys[i];
			}
		}

		if (!ok) {
			break;
		} else if (k == NULL && key_is(&key, "calibrated")) {
			ok = zcbor_bool_decode(zsd, &r->calibrated);
		} else if (k == NULL) {
			zassert_unreachable("unexpected key %.*s", (int)key.len, key.value);
		} else if (k->n == 0) {
			ok = decode_num(zsd, k->dst, r);
		} else {
			ok = zcbor_list_start_decode(zsd);
			for (size_t i = 0; ok && i < k->n; i++) {
				ok = decode_num(zsd, &k->dst[i], r);
			}
			ok = ok && zcbor_list_end_decode(zsd);
		}
	}

	return ok && zcbor_map_end_decode(zsd);
}

static bool decode_dirs(zcbor_state_t *zsd, struct rsp *r)
{
	bool ok = zcbor_list_start_decode(zsd);

	while (ok && !zcbor_array_at_end(zsd)) {
		struct zcbor_string s;

		ok = zcbor_tstr_decode(zsd, &s);
		if (ok && r->n_dirs < ARRAY_SIZE(r->dirs)) {
			copy_tstr(r->dirs[r->n_dirs++], sizeof(r->dirs[0]), &s);
		}
	}

	return ok && zcbor_list_end_decode(zsd);
}

static bool decode_files(zcbor_state_t *zsd, struct rsp *r)
{
	bool ok = zcbor_list_start_decode(zsd);

	while (ok && !zcbor_array_at_end(zsd)) {
		size_t i = r->n_files++;

		zassert_true(i < ARRAY_SIZE(r->names), "too many entries");
		ok = zcbor_map_start_decode(zsd);
		while (ok && !zcbor_array_at_end(zsd)) {
			struct zcbor_string key, s;

			ok = zcbor_tstr_decode(zsd, &key);
			if (ok && key_is(&key, "name")) {
				ok = zcbor_tstr_decode(zsd, &s);
				copy_tstr(r->names[i], sizeof(r->names[0]), &s);
			} else if (ok && key_is(&key, "size")) {
				ok = zcbor_uint64_decode(zsd, &r->sizes[i]);
			} else if (ok) {
				zassert_unreachable("unexpected key %.*s", (int)key.len, key.value);
			}
		}
		ok = ok && zcbor_map_end_decode(zsd);
	}

	return ok && zcbor_list_end_decode(zsd);
}

static void parse(const struct net_buf *nb, struct rsp *r)
{
	bool ok;

	memset(r, 0, sizeof(*r));
	zassert_true(nb->len >= SMP_HDR_LEN, "short response");

	r->op = nb->data[0] & 0x7;

	ZCBOR_STATE_D(zsd, 5, nb->data + SMP_HDR_LEN, nb->len - SMP_HDR_LEN, 1, 0);

	ok = zcbor_map_start_decode(zsd);
	while (ok && !zcbor_array_at_end(zsd)) {
		struct zcbor_string key, s;

		ok = zcbor_tstr_decode(zsd, &key);
		if (!ok) {
			break;
		}

		if (key_is(&key, "rc")) {
			ok = zcbor_int32_decode(zsd, &r->rc);
			r->has_rc = true;
		} else if (key_is(&key, "err")) {
			ok = decode_err(zsd, r);
		} else if (key_is(&key, "field")) {
			ok = zcbor_tstr_decode(zsd, &s);
			copy_tstr(r->field, sizeof(r->field), &s);
		} else if (key_is(&key, "saved")) {
			ok = zcbor_bool_decode(zsd, &r->saved);
			r->has_saved = true;
		} else if (key_is(&key, "state")) {
			ok = zcbor_tstr_decode(zsd, &s);
			copy_tstr(r->state, sizeof(r->state), &s);
		} else if (key_is(&key, "image")) {
			ok = zcbor_tstr_decode(zsd, &s);
			copy_tstr(r->image, sizeof(r->image), &s);
			r->has_image = true;
		} else if (key_is(&key, "writable")) {
			ok = zcbor_bool_decode(zsd, &r->writable);
			r->has_writable = true;
		} else if (key_is(&key, "in_flight")) {
			ok = zcbor_bool_decode(zsd, &r->in_flight);
		} else if (key_is(&key, "values")) {
			ok = decode_values(zsd, r);
		} else if (key_is(&key, "fields")) {
			ok = decode_fields(zsd, r);
		} else if (key_is(&key, "uptime_ms")) {
			ok = zcbor_int64_decode(zsd, &r->uptime_ms);
		} else if (key_is(&key, "imu")) {
			const struct num_key k[] = {
				{ "age_ms", &r->imu_age, 0 },
				{ "accel", r->accel, 3 },
				{ "gyro", r->gyro, 3 },
			};

			ok = decode_nums(zsd, r, k, ARRAY_SIZE(k));
			r->has_imu = true;
		} else if (key_is(&key, "baro")) {
			const struct num_key k[] = {
				{ "age_ms", &r->baro_age, 0 },
				{ "pressure", &r->pressure, 0 },
				{ "temperature", &r->temperature, 0 },
			};

			ok = decode_nums(zsd, r, k, ARRAY_SIZE(k));
			r->has_baro = true;
		} else if (key_is(&key, "flight")) {
			const struct num_key k[] = {
				{ "age_ms", &r->flight_age, 0 },
				{ "altitude", &r->altitude, 0 },
				{ "velocity", &r->velocity, 0 },
				{ "acceleration", &r->acceleration, 0 },
				{ "accel_vert", &r->accel_vert, 0 },
				{ "orientation", r->orientation, 3 },
			};

			ok = decode_nums(zsd, r, k, ARRAY_SIZE(k));
			r->has_flight = true;
		} else if (key_is(&key, "vbat")) {
			const struct num_key k[] = {
				{ "age_ms", &r->vbat_age, 0 },
				{ "voltage", &r->voltage, 0 },
			};

			ok = decode_nums(zsd, r, k, ARRAY_SIZE(k));
			r->has_vbat = true;
		} else if (key_is(&key, "dirs")) {
			ok = decode_dirs(zsd, r);
		} else if (key_is(&key, "files")) {
			ok = decode_files(zsd, r);
		} else if (key_is(&key, "next")) {
			ok = zcbor_uint32_decode(zsd, &r->next);
			r->has_next = true;
		} else if (key_is(&key, "off")) {
			ok = zcbor_uint64_decode(zsd, &r->off);
			r->has_off = true;
		} else if (key_is(&key, "len")) {
			ok = zcbor_uint64_decode(zsd, &r->len);
			r->has_len = true;
		} else if (key_is(&key, "data")) {
			ok = zcbor_bstr_decode(zsd, &s);
			zassert_true(s.len <= sizeof(r->data));
			memcpy(r->data, s.value, s.len);
			r->data_len = s.len;
		} else if (key_is(&key, "output")) {
			ok = zcbor_uint32_decode(zsd, &r->crc);
		} else if (key_is(&key, "r")) {
			ok = zcbor_any_skip(zsd, NULL);
			r->has_echo = true;
		} else {
			ok = zcbor_any_skip(zsd, NULL);
		}
	}

	zassert_true(ok && zcbor_map_end_decode(zsd), "malformed response CBOR");
}

/** @brief Send one SMP v2 request and parse the response into @p r. */
static void smp_xfer(uint8_t op, uint16_t group, uint8_t id,
		     const uint8_t *payload, size_t len, struct rsp *r)
{
	/* Large enough for an image upload chunk. */
	static uint8_t pkt[SMP_HDR_LEN + 1024];
	struct net_buf *nb;

	zassert_true(len <= sizeof(pkt) - SMP_HDR_LEN, "request too long");

	pkt[0] = op | (SMP_VERSION_2 << 3);
	pkt[1] = 0;
	sys_put_be16(len, &pkt[2]);
	sys_put_be16(group, &pkt[4]);
	pkt[6] = seq++;
	pkt[7] = id;
	memcpy(&pkt[SMP_HDR_LEN], payload, len);

	smp_dummy_clear_state();
	(void)smp_dummy_tx_pkt(pkt, SMP_HDR_LEN + len);
	smp_dummy_add_data();

	zassert_true(smp_dummy_wait_for_data(SMP_WAIT_S), "no SMP response");

	nb = smp_dummy_get_outgoing();
	zassert_not_null(nb);
	parse(nb, r);
	/* The response comes out of the SMP packet pool. */
	smp_packet_free(nb);
	zassert_equal(r->op, op + 1, "response op %u for request op %u", r->op, op);
}

static const uint8_t empty_map[] = { 0xbf, 0xff };

static void aurora_read(uint8_t id, struct rsp *r)
{
	smp_xfer(MGMT_OP_READ, AURORA_MGMT_GROUP_ID, id, empty_map,
		 sizeof(empty_map), r);
}

/**
 * @brief Send a thresholds write.
 *
 * @param n        Number of name/value pairs; 0 omits "values" entirely.
 * @param defaults NO_FLAG to omit, else the "defaults" value.
 * @param save     NO_FLAG to omit, else the "save" value.
 */
static void thresholds_write(const char *const names[], const int32_t vals[],
			     size_t n, int defaults, int save, struct rsp *r)
{
	uint8_t buf[256];
	bool ok;

	ZCBOR_STATE_E(zse, 3, buf, sizeof(buf), 0);

	ok = zcbor_map_start_encode(zse, 3);
	if (n > 0) {
		ok = ok && zcbor_tstr_put_lit(zse, "values") &&
		     zcbor_map_start_encode(zse, n);
		for (size_t i = 0; ok && i < n; i++) {
			ok = zcbor_tstr_put_term(zse, names[i], 32) &&
			     zcbor_int32_put(zse, vals[i]);
		}
		ok = ok && zcbor_map_end_encode(zse, n);
	}
	if (defaults != NO_FLAG) {
		ok = ok && zcbor_tstr_put_lit(zse, "defaults") &&
		     zcbor_bool_put(zse, defaults);
	}
	if (save != NO_FLAG) {
		ok = ok && zcbor_tstr_put_lit(zse, "save") &&
		     zcbor_bool_put(zse, save);
	}
	ok = ok && zcbor_map_end_encode(zse, 3);
	zassert_true(ok, "request encoding failed");

	smp_xfer(MGMT_OP_WRITE, AURORA_MGMT_GROUP_ID, AURORA_MGMT_ID_THRESHOLDS,
		 buf, zse->payload - buf, r);
}

static struct sm_thresholds running(void)
{
	struct sm_thresholds cur;

	sm_backend_get_thresholds(&cur);
	return cur;
}

static void assert_group_err(const struct rsp *r, enum aurora_mgmt_err err)
{
	zassert_true(r->has_err, "expected a group error");
	zassert_equal(r->err_group, AURORA_MGMT_GROUP_ID);
	zassert_equal(r->err_rc, err, "err.rc %u, expected %u", r->err_rc, err);
}

/*-----------------------------------------------------------
 * Fixtures
 *----------------------------------------------------------*/

/** @brief Recognisably non-default thresholds the tests start from. */
static const struct sm_thresholds start_cfg = {
	.T_AB = 30, .T_H = 50, .T_BB = 15, .T_M = 200, .T_L = 2,
	.T_OA = 85, .T_OI = 30, .N_OI = 10,
	.DT_AB = 900, .DT_L = 500,
	.TO_A = 60000, .TO_M = 2000, .TO_R = 900000,
};

static void erase_slot(int id)
{
	const struct flash_area *fa;

	zassert_ok(flash_area_open(id, &fa));
	zassert_ok(flash_area_erase(fa, 0, fa->fa_size));
	flash_area_close(fa);
}

static void mgmt_before(void *fixture)
{
	ARG_UNUSED(fixture);

	/* Both image slots blank: a board flashed over USB. */
	erase_slot(PARTITION_ID(slot0_partition));
	erase_slot(PARTITION_ID(slot1_partition));

	zassert_ok(sm_config_erase(), "could not clear the store");
	sm_init(&start_cfg, NULL);
	smp_dummy_enable();
}

static void mgmt_after(void *fixture)
{
	ARG_UNUSED(fixture);

	smp_dummy_disable();
	sm_deinit();
}

ZTEST_SUITE(aurora_mgmt, NULL, NULL, mgmt_before, mgmt_after, NULL);

/*-----------------------------------------------------------
 * state
 *----------------------------------------------------------*/

ZTEST(aurora_mgmt, test_state_idle)
{
	struct rsp r;

	aurora_read(AURORA_MGMT_ID_STATE, &r);

	zassert_false(r.has_rc || r.has_err);
	zassert_str_equal(r.state, sm_state_str(SM_IDLE));
	zassert_true(r.has_writable && r.writable);
	zassert_false(r.in_flight);
}

ZTEST(aurora_mgmt, test_state_armed_not_writable)
{
	struct rsp r;

	sm_update_force(SM_ARMED);
	aurora_read(AURORA_MGMT_ID_STATE, &r);

	zassert_str_equal(r.state, sm_state_str(SM_ARMED));
	zassert_true(r.has_writable);
	zassert_false(r.writable);
}

/*-----------------------------------------------------------
 * thresholds / threshold_info
 *----------------------------------------------------------*/

ZTEST(aurora_mgmt, test_thresholds_read)
{
	size_t count;
	struct rsp r;

	sm_config_fields(&count);
	aurora_read(AURORA_MGMT_ID_THRESHOLDS, &r);

	zassert_false(r.has_rc || r.has_err);
	zassert_equal(r.n_values, count);
	zassert_mem_equal(&r.values, &start_cfg, sizeof(start_cfg));
}

ZTEST(aurora_mgmt, test_threshold_info)
{
	size_t count;
	struct rsp r;

	sm_config_fields(&count);
	aurora_read(AURORA_MGMT_ID_THRESHOLD_INFO, &r);

	zassert_false(r.has_rc || r.has_err);
	zassert_equal(r.n_fields, count);
	zassert_equal(r.t_m_default, CONFIG_MAIN_DESCENT_HEIGHT);
}

ZTEST(aurora_mgmt, test_write_applies_and_saves)
{
	static const char *const names[] = { "T_M", "TO_A" };
	static const int32_t vals[] = { 123, 45000 };
	struct sm_thresholds stored;
	struct rsp r;

	thresholds_write(names, vals, ARRAY_SIZE(names), NO_FLAG, NO_FLAG, &r);

	zassert_false(r.has_rc || r.has_err);
	zassert_true(r.has_saved && r.saved);
	zassert_equal(r.values.T_M, 123);
	zassert_equal(r.values.TO_A, 45000);
	/* Untouched fields keep their running value. */
	zassert_equal(r.values.T_AB, start_cfg.T_AB);

	zassert_equal(running().T_M, 123);
	zassert_ok(sm_config_load(&stored));
	zassert_equal(stored.T_M, 123);
	zassert_equal(stored.TO_A, 45000);
}

ZTEST(aurora_mgmt, test_write_no_save)
{
	static const char *const names[] = { "t_m" }; /* case-insensitive */
	static const int32_t vals[] = { 77 };
	struct sm_thresholds stored;
	struct rsp r;

	thresholds_write(names, vals, 1, NO_FLAG, false, &r);

	zassert_false(r.has_rc || r.has_err);
	zassert_true(r.has_saved);
	zassert_false(r.saved);
	zassert_equal(running().T_M, 77);
	zassert_equal(sm_config_load(&stored), -ENOENT,
		      "save=false must not touch the store");
}

ZTEST(aurora_mgmt, test_write_defaults)
{
	static const char *const names[] = { "T_H" };
	static const int32_t vals[] = { 99 };
	struct sm_thresholds def;
	struct rsp r;

	sm_config_defaults(&def);
	def.T_H = 99;

	/* Defaults first, then the given values on top. */
	thresholds_write(names, vals, 1, true, NO_FLAG, &r);

	zassert_false(r.has_rc || r.has_err);
	zassert_true(r.saved);
	zassert_mem_equal(&r.values, &def, sizeof(def));
	zassert_equal(running().T_M, CONFIG_MAIN_DESCENT_HEIGHT);
}

ZTEST(aurora_mgmt, test_write_unknown_field_rejects_all)
{
	static const char *const names[] = { "T_M", "T_NOPE" };
	static const int32_t vals[] = { 55, 1 };
	struct rsp r;

	thresholds_write(names, vals, ARRAY_SIZE(names), NO_FLAG, NO_FLAG, &r);

	assert_group_err(&r, AURORA_MGMT_ERR_FIELD_UNKNOWN);
	zassert_str_equal(r.field, "T_NOPE");
	zassert_equal(running().T_M, start_cfg.T_M, "partial write applied");
}

ZTEST(aurora_mgmt, test_write_out_of_range_rejects_all)
{
	static const char *const names[] = { "T_M", "T_OA" };
	static const int32_t vals[] = { 55, 91 };
	struct rsp r;

	thresholds_write(names, vals, ARRAY_SIZE(names), NO_FLAG, NO_FLAG, &r);

	assert_group_err(&r, AURORA_MGMT_ERR_FIELD_RANGE);
	zassert_str_equal(r.field, "T_OA");
	zassert_equal(running().T_M, start_cfg.T_M, "partial write applied");
}

ZTEST(aurora_mgmt, test_write_empty_is_invalid)
{
	struct rsp r;

	thresholds_write(NULL, NULL, 0, NO_FLAG, NO_FLAG, &r);

	zassert_true(r.has_rc);
	zassert_equal(r.rc, MGMT_ERR_EINVAL);
}

ZTEST(aurora_mgmt, test_write_after_landing_refused)
{
	static const char *const names[] = { "T_M" };
	static const int32_t vals[] = { 55 };
	struct rsp r;

	/* The flight lock lets writes through once landed, but the state
	 * machine still only takes new thresholds in IDLE.
	 */
	sm_update_force(SM_LANDED);
	zassert_true(aurora_mgmt_writable());

	thresholds_write(names, vals, 1, NO_FLAG, NO_FLAG, &r);

	zassert_true(r.has_rc);
	zassert_equal(r.rc, MGMT_ERR_EBADSTATE);
	zassert_equal(running().T_M, start_cfg.T_M);
}

/*-----------------------------------------------------------
 * Flight lock
 *----------------------------------------------------------*/

ZTEST(aurora_mgmt, test_lock_writable_states)
{
	static const struct {
		enum sm_state state;
		bool writable;
	} cases[] = {
		{ SM_IDLE, true },      { SM_ARMED, false },
		{ SM_BOOST, false },    { SM_BURNOUT, false },
		{ SM_APOGEE, false },   { SM_MAIN, false },
		{ SM_REDUNDANT, false }, { SM_LANDED, true },
		{ SM_ERROR, false },
	};

	for (size_t i = 0; i < ARRAY_SIZE(cases); i++) {
		sm_update_force(cases[i].state);
		zassert_equal(aurora_mgmt_writable(), cases[i].writable,
			      "%s: writable should be %d",
			      sm_state_str(cases[i].state), cases[i].writable);
	}
}

ZTEST(aurora_mgmt, test_lock_refuses_threshold_write_when_armed)
{
	static const char *const names[] = { "T_M" };
	static const int32_t vals[] = { 55 };
	struct rsp r;

	sm_update_force(SM_ARMED);
	thresholds_write(names, vals, 1, NO_FLAG, NO_FLAG, &r);

	zassert_true(r.has_rc);
	zassert_equal(r.rc, MGMT_ERR_EBADSTATE);
	zassert_equal(running().T_M, start_cfg.T_M);
}

ZTEST(aurora_mgmt, test_lock_allows_reads_in_flight)
{
	struct rsp r;

	sm_update_force(SM_BOOST);
	aurora_read(AURORA_MGMT_ID_THRESHOLDS, &r);

	zassert_false(r.has_rc || r.has_err);
	zassert_mem_equal(&r.values, &start_cfg, sizeof(start_cfg));
}

ZTEST(aurora_mgmt, test_lock_refuses_os_reset_in_flight)
{
	struct rsp r;

	/* Were the lock broken, this would reboot the test image - which
	 * fails the run just as loudly.
	 */
	sm_update_force(SM_APOGEE);
	smp_xfer(MGMT_OP_WRITE, MGMT_GROUP_ID_OS, OS_MGMT_ID_RESET,
		 empty_map, sizeof(empty_map), &r);

	zassert_true(r.has_rc);
	zassert_equal(r.rc, MGMT_ERR_EBADSTATE);
}

ZTEST(aurora_mgmt, test_lock_allows_echo_when_armed)
{
	/* {"d": "hi"} */
	static const uint8_t echo[] = { 0xbf, 0x61, 'd', 0x62, 'h', 'i', 0xff };
	struct rsp r;

	sm_update_force(SM_ARMED);
	smp_xfer(MGMT_OP_WRITE, MGMT_GROUP_ID_OS, OS_MGMT_ID_ECHO,
		 echo, sizeof(echo), &r);

	zassert_false(r.has_rc || r.has_err);
	zassert_true(r.has_echo);
}

/*-----------------------------------------------------------
 * sensors
 *----------------------------------------------------------*/

static void publish_samples(void)
{
	const struct imu_data imu = {
		.accel = { { 1, 500000 }, { -9, -810000 }, { 0, 0 } },
		.gyro = { { 0, 123456 }, { 0, -1000 }, { 2, 0 } },
	};
	const struct baro_data baro = {
		.pressure = { 101, 325000 },
		.temperature = { 23, 450000 },
	};
	const struct vbat_data vbat = { .voltage = { 7, 920000 } };

	zassert_ok(zbus_chan_pub(&imu_data_chan, &imu, K_SECONDS(1)));
	zassert_ok(zbus_chan_pub(&baro_data_chan, &baro, K_SECONDS(1)));
	zassert_ok(zbus_chan_pub(&vbat_data_chan, &vbat, K_SECONDS(1)));
}

static void flight_update(double acceleration)
{
	const struct sm_inputs in = {
		.calibrated = 1,
		.altitude = 12.3456,
		.acceleration = acceleration,
		.accel_vert = -0.5,
		.orientation = { 90.0, -1.25, 0.0004 },
	};

	sm_update(&in);
}

ZTEST(aurora_mgmt, test_sensors_values)
{
	struct rsp r;

	publish_samples();
	flight_update(9.81);
	aurora_read(AURORA_MGMT_ID_SENSORS, &r);

	zassert_false(r.has_rc || r.has_err);
	zassert_true(r.has_imu && r.has_baro && r.has_flight && r.has_vbat);
	zassert_true(r.uptime_ms > 0);

	zassert_equal(r.accel[0], 1500);
	zassert_equal(r.accel[1], -9810);
	zassert_equal(r.accel[2], 0);
	zassert_equal(r.gyro[0], 123);
	zassert_equal(r.gyro[1], -1);
	zassert_equal(r.gyro[2], 2000);

	zassert_equal(r.pressure, 101325, "pressure %lld Pa", r.pressure);
	zassert_equal(r.temperature, 23450);

	zassert_equal(r.altitude, 12346, "altitude %lld mm", r.altitude);
	zassert_equal(r.acceleration, 9810);
	zassert_equal(r.accel_vert, -500);
	zassert_equal(r.orientation[0], 90000);
	zassert_equal(r.orientation[1], -1250);
	zassert_equal(r.orientation[2], 0);
	zassert_true(r.calibrated);

	zassert_equal(r.voltage, 7920);
	zassert_equal(r.n_nil, 0);
}

ZTEST(aurora_mgmt, test_sensors_age)
{
	struct rsp r;

	publish_samples();
	flight_update(9.81);
	k_msleep(50);
	aurora_read(AURORA_MGMT_ID_SENSORS, &r);

	zassert_true(r.imu_age >= 50 && r.imu_age < 1000, "imu age %lld", r.imu_age);
	zassert_true(r.baro_age >= 50 && r.baro_age < 1000);
	zassert_true(r.flight_age >= 50 && r.flight_age < 1000);
	zassert_true(r.vbat_age >= 50 && r.vbat_age < 1000);
}

ZTEST(aurora_mgmt, test_sensors_no_flight_before_update)
{
	struct rsp r;

	/* mgmt_before() reset the state machine; no sm_update() since. */
	aurora_read(AURORA_MGMT_ID_SENSORS, &r);

	zassert_false(r.has_rc || r.has_err);
	zassert_true(r.uptime_ms > 0);
	zassert_false(r.has_flight);
}

ZTEST(aurora_mgmt, test_sensors_non_finite_is_null)
{
	struct rsp r;

	flight_update(NAN);
	aurora_read(AURORA_MGMT_ID_SENSORS, &r);

	zassert_true(r.has_flight);
	zassert_equal(r.n_nil, 1, "%zu nulls", r.n_nil);
	zassert_equal(r.altitude, 12346, "other fields still encoded");
}

ZTEST(aurora_mgmt, test_sensors_readable_in_flight)
{
	struct rsp r;

	flight_update(9.81);
	sm_update_force(SM_BOOST);
	aurora_read(AURORA_MGMT_ID_SENSORS, &r);

	zassert_false(r.has_rc || r.has_err);
	zassert_true(r.has_flight);
}

/*-----------------------------------------------------------
 * files and fs_mgmt
 *----------------------------------------------------------*/

#define DATA_DIR CONFIG_AURORA_MGMT_FILES_DATA_DIR
#define AUDIT_DIR CONFIG_AURORA_MGMT_FILES_AUDIT_DIR
#define BIG_FILE DATA_DIR "/flight_0.bin"
#define BIG_SIZE 5000
#define N_LONG 30

static uint8_t pattern(size_t i)
{
	return (uint8_t)(i * 7U + (i >> 8));
}

static void write_file(const char *path, size_t size)
{
	struct fs_file_t f;

	fs_file_t_init(&f);
	zassert_ok(fs_open(&f, path, FS_O_CREATE | FS_O_WRITE));
	for (size_t i = 0; i < size; i++) {
		uint8_t b = pattern(i);

		zassert_equal(fs_write(&f, &b, 1), 1);
	}
	zassert_ok(fs_close(&f));
}

/** @brief One big file plus N_LONG with long names, so listings need pages. */
static void *files_setup(void)
{
	static bool done;
	char path[96];

	if (done) {
		return NULL;
	}

	zassert_ok(fs_mkdir(DATA_DIR));
	write_file(BIG_FILE, BIG_SIZE);
	for (int i = 0; i < N_LONG; i++) {
		snprintf(path, sizeof(path), "%s/a_rather_long_log_file_name_%02d.bin", DATA_DIR, i);
		write_file(path, i);
	}
	zassert_ok(fs_mkdir(DATA_DIR "/subdir"));
	done = true;

	return NULL;
}

/** @brief files request; NULL @p dir lists the directories, -1 omits start. */
static void files_read(const char *dir, int32_t start, struct rsp *r)
{
	uint8_t buf[128];
	bool ok;

	ZCBOR_STATE_E(zse, 1, buf, sizeof(buf), 0);

	ok = zcbor_map_start_encode(zse, 2);
	if (dir != NULL) {
		ok = ok && zcbor_tstr_put_lit(zse, "dir") && zcbor_tstr_put_term(zse, dir, 64);
	}
	if (start >= 0) {
		ok = ok && zcbor_tstr_put_lit(zse, "start") && zcbor_uint32_put(zse, start);
	}
	ok = ok && zcbor_map_end_encode(zse, 2);
	zassert_true(ok, "request encoding failed");

	smp_xfer(MGMT_OP_READ, AURORA_MGMT_GROUP_ID, AURORA_MGMT_ID_FILES, buf,
		 zse->payload - buf, r);
}

/** @brief fs_mgmt request with a name, an offset and an optional CRC type. */
static void fs_req(uint8_t op, uint8_t id, const char *name, int64_t off, bool crc,
		   struct rsp *r)
{
	uint8_t buf[160];
	bool ok;

	ZCBOR_STATE_E(zse, 1, buf, sizeof(buf), 0);

	ok = zcbor_map_start_encode(zse, 4) && zcbor_tstr_put_lit(zse, "name") &&
	     zcbor_tstr_put_term(zse, name, 96);
	if (off >= 0) {
		ok = ok && zcbor_tstr_put_lit(zse, "off") && zcbor_uint64_put(zse, off);
	}
	if (crc) {
		ok = ok && zcbor_tstr_put_lit(zse, "type") && zcbor_tstr_put_lit(zse, "crc32");
	}
	if (op == MGMT_OP_WRITE) {
		static const uint8_t payload[4] = { 1, 2, 3, 4 };

		ok = ok && zcbor_tstr_put_lit(zse, "data") &&
		     zcbor_bstr_encode_ptr(zse, payload, sizeof(payload)) &&
		     zcbor_tstr_put_lit(zse, "len") && zcbor_uint32_put(zse, sizeof(payload));
	}
	ok = ok && zcbor_map_end_encode(zse, 4);
	zassert_true(ok);

	smp_xfer(op, MGMT_GROUP_ID_FS, id, buf, zse->payload - buf, r);
}

static void download(const char *name, int64_t off, struct rsp *r)
{
	fs_req(MGMT_OP_READ, FS_MGMT_ID_FILE, name, off, false, r);
}

ZTEST(aurora_mgmt, test_files_lists_dirs)
{
	struct rsp r;

	files_setup();
	files_read(NULL, -1, &r);

	zassert_false(r.has_rc || r.has_err);
	/* The log directory is not configured in this test, so not listed. */
	zassert_equal(r.n_dirs, 2);
	zassert_str_equal(r.dirs[0], DATA_DIR);
	zassert_str_equal(r.dirs[1], AUDIT_DIR);
}

ZTEST(aurora_mgmt, test_files_pages_cover_dir_once)
{
	static struct rsp r;
	bool seen[N_LONG + 1] = { false };
	size_t total = 0;
	int pages = 0;
	int32_t start = 0;

	files_setup();
	do {
		files_read(DATA_DIR, start, &r);
		zassert_false(r.has_rc || r.has_err, "rc %d", r.rc);
		pages++;

		for (size_t i = 0; i < r.n_files; i++) {
			int n;

			if (strcmp(r.names[i], "flight_0.bin") == 0) {
				zassert_equal(r.sizes[i], BIG_SIZE);
				n = N_LONG;
			} else {
				zassert_equal(sscanf(r.names[i], "a_rather_long_log_file_name_%d.bin",
						     &n), 1, "unexpected %s", r.names[i]);
				zassert_equal(r.sizes[i], n);
			}
			zassert_false(seen[n], "%s listed twice", r.names[i]);
			seen[n] = true;
			total++;
		}
		start = r.next;
	} while (r.has_next);

	/* Every file once, the subdirectory never, and it took pages. */
	zassert_equal(total, N_LONG + 1);
	zassert_true(pages > 1, "%d page(s)", pages);
}

ZTEST(aurora_mgmt, test_files_missing_dir_is_empty)
{
	struct rsp r;

	files_read(AUDIT_DIR, -1, &r);

	zassert_false(r.has_rc || r.has_err);
	zassert_equal(r.n_files, 0);
	zassert_false(r.has_next);
}

ZTEST(aurora_mgmt, test_files_other_dir_denied)
{
	struct rsp r;

	files_read("/RAM:", -1, &r);
	zassert_equal(r.rc, MGMT_ERR_EACCESSDENIED);

	files_read(DATA_DIR "/subdir", -1, &r);
	zassert_equal(r.rc, MGMT_ERR_EACCESSDENIED);
}

ZTEST(aurora_mgmt, test_download_whole_file)
{
	static struct rsp r;
	uint64_t off = 0;
	uint64_t len = 0;
	int chunks = 0;

	files_setup();
	do {
		download(BIG_FILE, off, &r);
		zassert_false(r.has_rc || r.has_err, "rc %d at %llu", r.rc, off);
		zassert_equal(r.off, off);
		if (off == 0) {
			zassert_true(r.has_len);
			len = r.len;
		}
		zassert_true(r.data_len > 0);
		for (size_t i = 0; i < r.data_len; i++) {
			zassert_equal(r.data[i], pattern(off + i), "byte %llu", off + i);
		}
		off += r.data_len;
		chunks++;
	} while (off < len);

	zassert_equal(len, BIG_SIZE);
	zassert_true(chunks > 1);
}

ZTEST(aurora_mgmt, test_download_status_and_crc)
{
	static uint8_t content[BIG_SIZE];
	struct rsp r;

	files_setup();
	for (size_t i = 0; i < BIG_SIZE; i++) {
		content[i] = pattern(i);
	}

	fs_req(MGMT_OP_READ, FS_MGMT_ID_STAT, BIG_FILE, -1, false, &r);
	zassert_false(r.has_rc || r.has_err);
	zassert_equal(r.len, BIG_SIZE);

	fs_req(MGMT_OP_READ, FS_MGMT_ID_HASH_CHECKSUM, BIG_FILE, -1, true, &r);
	zassert_false(r.has_rc || r.has_err, "rc %d", r.rc);
	zassert_equal(r.crc, crc32_ieee(content, sizeof(content)));
}

ZTEST(aurora_mgmt, test_download_outside_dirs_denied)
{
	static const char *const paths[] = {
		"/RAM:/secret.bin",
		DATA_DIR,
		DATA_DIR "/subdir/x.bin",
		DATA_DIR "/../DATA/flight_0.bin",
		DATA_DIR "/..",
		DATA_DIR "/",
	};
	struct rsp r;

	files_setup();
	for (size_t i = 0; i < ARRAY_SIZE(paths); i++) {
		download(paths[i], 0, &r);
		zassert_equal(r.rc, MGMT_ERR_EACCESSDENIED, "%s: rc %d", paths[i], r.rc);

		fs_req(MGMT_OP_READ, FS_MGMT_ID_STAT, paths[i], -1, false, &r);
		zassert_equal(r.rc, MGMT_ERR_EACCESSDENIED, "%s: stat rc %d", paths[i], r.rc);
	}
}

ZTEST(aurora_mgmt, test_upload_denied)
{
	struct fs_dirent st;
	struct rsp r;

	fs_req(MGMT_OP_WRITE, FS_MGMT_ID_FILE, DATA_DIR "/new.bin", 0, false, &r);

	zassert_equal(r.rc, MGMT_ERR_EACCESSDENIED);
	zassert_equal(fs_stat(DATA_DIR "/new.bin", &st), -ENOENT);
}

ZTEST(aurora_mgmt, test_lock_refuses_card_reads_when_armed)
{
	struct rsp r;

	files_setup();
	sm_update_force(SM_ARMED);

	files_read(NULL, -1, &r);
	zassert_equal(r.rc, MGMT_ERR_EBADSTATE, "files rc %d", r.rc);

	download(BIG_FILE, 0, &r);
	zassert_equal(r.rc, MGMT_ERR_EBADSTATE, "download rc %d", r.rc);

	fs_req(MGMT_OP_READ, FS_MGMT_ID_STAT, BIG_FILE, -1, false, &r);
	zassert_equal(r.rc, MGMT_ERR_EBADSTATE, "stat rc %d", r.rc);
}

ZTEST(aurora_mgmt, test_lock_stops_running_download)
{
	static struct rsp r;

	files_setup();
	download(BIG_FILE, 0, &r);
	zassert_false(r.has_rc || r.has_err);

	sm_update_force(SM_ARMED);
	download(BIG_FILE, r.data_len, &r);

	zassert_equal(r.rc, MGMT_ERR_EBADSTATE);
}

ZTEST(aurora_mgmt, test_lock_allows_card_reads_after_landing)
{
	struct rsp r;

	files_setup();
	sm_update_force(SM_LANDED);

	files_read(DATA_DIR, -1, &r);
	zassert_false(r.has_rc || r.has_err, "rc %d", r.rc);
	zassert_true(r.n_files > 0);
}

/*-----------------------------------------------------------
 * Firmware update: image group guard rails (lib/mgmt/image.c)
 *
 * img_mgmt runs for real on qemu_x86's sim flash: images are uploaded over
 * SMP into slot1_partition and marked with "image test", and the boot
 * trailers are MCUboot's own.  Only the swap that MCUboot would do on the
 * next reset is out of reach; the trailer it leaves behind is written
 * directly (mark_trial()).
 *----------------------------------------------------------*/

/* bootutil_priv.h, not exported, but linked in. */
int boot_write_magic(const struct flash_area *fap);
int boot_write_copy_done(const struct flash_area *fap);

#define IMG_BODY_LEN    600
#define IMG_CHUNK       512
#define TLV_SHA256      0x10
#define SHA256_LEN      32

/* This test build's own board ID (prj.conf), and another board's. */
static const char *const own_vid = CONFIG_AURORA_MGMT_IMAGE_VID;
static const char *const own_cid = CONFIG_AURORA_MGMT_IMAGE_CID;
static const char *const other_vid = "00000000-1111-2222-3333-444444444444";
static const char *const other_cid = "a32aca7f-7432-59c2-b3ba-6a2777993546";

static void uuid_bytes(const char *s, uint8_t out[16])
{
	size_t n = 0;

	for (; *s != '\0'; s++) {
		if (*s == '-') {
			continue;
		}
		uint8_t v = (*s <= '9') ? *s - '0' : (*s | 0x20) - 'a' + 10;

		out[n / 2] = (n % 2 == 0) ? (uint8_t)(v << 4) : (out[n / 2] | v);
		n++;
	}
	zassert_equal(n, 32, "bad UUID %s", s);
}

/**
 * @brief Build a minimal MCUboot image: header, body, protected TLVs with
 *        the given IDs (either may be NULL), and the hash TLV img_mgmt
 *        looks images up by.
 *
 * @return Length of the image in @p buf.
 */
static size_t build_image(uint8_t *buf, const char *vid, const char *cid,
			  uint8_t hash[SHA256_LEN])
{
	static uint8_t serial;
	size_t n_ids = (vid != NULL) + (cid != NULL);
	uint16_t prot = n_ids ? 4 + n_ids * (4 + 16) : 0;
	size_t off = 32;

	memset(buf, 0, 32);
	sys_put_le32(0x96f3b83d, &buf[0]); /* ih_magic */
	sys_put_le16(32, &buf[8]);         /* ih_hdr_size */
	sys_put_le16(prot, &buf[10]);      /* ih_protect_tlv_size */
	sys_put_le32(IMG_BODY_LEN, &buf[12]);
	buf[20] = 1;                       /* ih_ver.iv_major */

	for (size_t i = 0; i < IMG_BODY_LEN; i++) {
		buf[off++] = (uint8_t)i;
	}

	if (prot != 0) {
		sys_put_le16(0x6908, &buf[off]);
		sys_put_le16(prot, &buf[off + 2]);
		off += 4;
		if (vid != NULL) {
			sys_put_le16(0x74, &buf[off]);
			sys_put_le16(16, &buf[off + 2]);
			uuid_bytes(vid, &buf[off + 4]);
			off += 20;
		}
		if (cid != NULL) {
			sys_put_le16(0x75, &buf[off]);
			sys_put_le16(16, &buf[off + 2]);
			uuid_bytes(cid, &buf[off + 4]);
			off += 20;
		}
	}

	/* Unprotected TLVs: only the hash, made unique per image. */
	sys_put_le16(0x6907, &buf[off]);
	sys_put_le16(4 + 4 + SHA256_LEN, &buf[off + 2]);
	sys_put_le16(TLV_SHA256, &buf[off + 4]);
	sys_put_le16(SHA256_LEN, &buf[off + 6]);
	off += 8;
	serial++;
	for (size_t i = 0; i < SHA256_LEN; i++) {
		hash[i] = (uint8_t)(serial * 31 + i);
	}
	memcpy(&buf[off], hash, SHA256_LEN);
	off += SHA256_LEN;

	return off;
}

/** @brief One upload request; @p total is sent with the first chunk only. */
static void upload_chunk(const uint8_t *data, size_t len, size_t off, size_t total,
			 struct rsp *r)
{
	uint8_t buf[IMG_CHUNK + 64];
	bool ok;

	ZCBOR_STATE_E(zse, 2, buf, sizeof(buf), 0);

	ok = zcbor_map_start_encode(zse, 4) &&
	     zcbor_tstr_put_lit(zse, "image") && zcbor_uint32_put(zse, 0) &&
	     zcbor_tstr_put_lit(zse, "off") && zcbor_uint32_put(zse, off);
	if (off == 0) {
		ok = ok && zcbor_tstr_put_lit(zse, "len") && zcbor_uint32_put(zse, total);
	}
	ok = ok && zcbor_tstr_put_lit(zse, "data") && zcbor_bstr_encode_ptr(zse, data, len) &&
	     zcbor_map_end_encode(zse, 4);
	zassert_true(ok, "upload encoding failed");

	smp_xfer(MGMT_OP_WRITE, MGMT_GROUP_ID_IMAGE, IMG_MGMT_ID_UPLOAD, buf,
		 zse->payload - buf, r);
}

/** @brief Upload a whole image over SMP; it must be accepted. */
static void upload(const uint8_t *img, size_t len)
{
	static struct rsp r; /* too big for the stack */

	for (size_t off = 0; off < len; off += IMG_CHUNK) {
		upload_chunk(&img[off], MIN(IMG_CHUNK, len - off), off, len, &r);
		zassert_false(r.has_err || (r.has_rc && r.rc != 0),
			      "upload refused at %zu: rc %d", off, r.rc);
		zassert_equal(r.off, MIN(off + IMG_CHUNK, len));
	}
}

/** @brief "image test" (@p confirm false) or "image confirm" of @p hash. */
static void image_state_write(const uint8_t *hash, bool confirm, struct rsp *r)
{
	uint8_t buf[96];
	bool ok;

	ZCBOR_STATE_E(zse, 2, buf, sizeof(buf), 0);

	ok = zcbor_map_start_encode(zse, 2);
	if (hash != NULL) {
		ok = ok && zcbor_tstr_put_lit(zse, "hash") &&
		     zcbor_bstr_encode_ptr(zse, hash, SHA256_LEN);
	}
	ok = ok && zcbor_tstr_put_lit(zse, "confirm") && zcbor_bool_put(zse, confirm) &&
	     zcbor_map_end_encode(zse, 2);
	zassert_true(ok, "state write encoding failed");

	smp_xfer(MGMT_OP_WRITE, MGMT_GROUP_ID_IMAGE, IMG_MGMT_ID_STATE, buf,
		 zse->payload - buf, r);
}

static void image_erase(struct rsp *r)
{
	static const uint8_t req[] = { 0xa1, 0x64, 's', 'l', 'o', 't', 0x01 };

	smp_xfer(MGMT_OP_WRITE, MGMT_GROUP_ID_IMAGE, IMG_MGMT_ID_ERASE, req, sizeof(req), r);
}

static void assert_ok(const struct rsp *r)
{
	zassert_false(r->has_err, "group %u error %u", r->err_group, r->err_rc);
	zassert_false(r->has_rc && r->rc != 0, "rc %d", r->rc);
}

static void assert_image(const char *status)
{
	static struct rsp r; /* too big for the stack */

	aurora_read(AURORA_MGMT_ID_STATE, &r);
	zassert_true(r.has_image, "state has no image field");
	zassert_str_equal(r.image, status);
}

/**
 * @brief The running image has just been swapped in for a test, as MCUboot
 *        leaves the trailer: magic and copy_done set, image_ok not.
 */
static void mark_trial(void)
{
	const struct flash_area *fa;

	zassert_ok(flash_area_open(PARTITION_ID(slot0_partition), &fa));
	zassert_ok(boot_write_magic(fa));
	zassert_ok(boot_write_copy_done(fa));
	flash_area_close(fa);
	zassert_equal(mcuboot_swap_type(), BOOT_SWAP_TYPE_REVERT);
	zassert_false(boot_is_img_confirmed());
}

/** @brief Try to arm on the pad; returns the state the machine ends in. */
static enum sm_state try_arm(void)
{
	struct sm_inputs in = {
		.armed = 1, .log_ready = 1, .calibrated = 1,
		.orientation = { 0.0, 90.0 - start_cfg.T_OA, 0.0 },
	};

	sm_update(&in);

	return sm_get_state();
}

ZTEST(aurora_mgmt, test_state_reports_image)
{
	assert_image("confirmed");

	zassert_ok(boot_request_upgrade(BOOT_UPGRADE_TEST));
	(void)sm_image_refresh();
	assert_image("pending");

	erase_slot(PARTITION_ID(slot1_partition));
	mark_trial();
	(void)sm_image_refresh();
	assert_image("unconfirmed");
}

/** Upload, test, and the vehicle no longer arms until the swap is done. */
ZTEST(aurora_mgmt, test_image_test_own_board)
{
	static uint8_t img[1024];
	uint8_t hash[SHA256_LEN];
	static struct rsp r; /* too big for the stack */

	upload(img, build_image(img, own_vid, own_cid, hash));
	assert_image("confirmed");

	image_state_write(hash, false, &r);
	assert_ok(&r);

	zassert_equal(mcuboot_swap_type(), BOOT_SWAP_TYPE_TEST, "image not marked for test");
	/* Refreshed by the command itself, not by the test. */
	assert_image("pending");
	zassert_equal(try_arm(), SM_IDLE, "armed with a swap pending");
}

static void expect_test_refused(const char *vid, const char *cid, enum aurora_mgmt_err err)
{
	static uint8_t img[1024];
	uint8_t hash[SHA256_LEN];
	static struct rsp r; /* too big for the stack */

	upload(img, build_image(img, vid, cid, hash));
	image_state_write(hash, false, &r);

	assert_group_err(&r, err);
	zassert_equal(mcuboot_swap_type(), BOOT_SWAP_TYPE_NONE, "refused image marked anyway");
	assert_image("confirmed");
	zassert_equal(try_arm(), SM_ARMED, "a refused test must not block arming");
}

ZTEST(aurora_mgmt, test_image_test_other_board_refused)
{
	expect_test_refused(own_vid, other_cid, AURORA_MGMT_ERR_IMAGE_WRONG_BOARD);
}

ZTEST(aurora_mgmt, test_image_test_other_vendor_refused)
{
	expect_test_refused(other_vid, own_cid, AURORA_MGMT_ERR_IMAGE_WRONG_BOARD);
}

ZTEST(aurora_mgmt, test_image_test_no_board_id_refused)
{
	expect_test_refused(NULL, NULL, AURORA_MGMT_ERR_IMAGE_NO_BOARD_ID);
}

ZTEST(aurora_mgmt, test_image_test_half_board_id_refused)
{
	expect_test_refused(NULL, own_cid, AURORA_MGMT_ERR_IMAGE_NO_BOARD_ID);
}

/** Confirming another slot without a trial boot is turned off. */
ZTEST(aurora_mgmt, test_image_confirm_other_slot_refused)
{
	static uint8_t img[1024];
	uint8_t hash[SHA256_LEN];
	static struct rsp r; /* too big for the stack */

	upload(img, build_image(img, own_vid, own_cid, hash));
	image_state_write(hash, true, &r);

	zassert_true(r.has_err || (r.has_rc && r.rc != 0), "confirmed an untested image");
	zassert_equal(mcuboot_swap_type(), BOOT_SWAP_TYPE_NONE);
}

/**
 * Right after a swap the trial image can always be confirmed, whatever the
 * other slot holds; arming works again afterwards.
 */
ZTEST(aurora_mgmt, test_image_confirm_on_trial)
{
	static uint8_t img[1024];
	uint8_t hash[SHA256_LEN];
	static struct rsp r; /* too big for the stack */

	/* Uploads are not checked, only marking is. */
	upload(img, build_image(img, NULL, NULL, hash));
	mark_trial();
	(void)sm_image_refresh();
	zassert_equal(try_arm(), SM_IDLE, "armed on an unconfirmed image");

	image_state_write(NULL, true, &r);
	assert_ok(&r);

	zassert_true(boot_is_img_confirmed(), "confirm did not reach the trailer");
	assert_image("confirmed");
	zassert_equal(try_arm(), SM_ARMED);
}

/**
 * An image that is unconfirmed without a swap (flashed with imgtool --pad)
 * lets img_mgmt mark the other slot, so the board ID is checked there too.
 */
ZTEST(aurora_mgmt, test_image_test_checked_when_padded)
{
	static uint8_t img[1024];
	const struct flash_area *fa;
	uint8_t hash[SHA256_LEN];
	static struct rsp r; /* too big for the stack */

	upload(img, build_image(img, own_vid, other_cid, hash));

	zassert_ok(flash_area_open(PARTITION_ID(slot0_partition), &fa));
	zassert_ok(boot_write_magic(fa));
	flash_area_close(fa);
	zassert_false(boot_is_img_confirmed());

	image_state_write(hash, false, &r);
	assert_group_err(&r, AURORA_MGMT_ERR_IMAGE_WRONG_BOARD);
	zassert_not_equal(mcuboot_swap_type(), BOOT_SWAP_TYPE_TEST);
}

/** Upload, test and erase are writes: refused while armed and in flight. */
ZTEST(aurora_mgmt, test_image_writes_refused_when_armed)
{
	static const enum sm_state states[] = { SM_ARMED, SM_BOOST, SM_APOGEE };
	static uint8_t img[1024];
	uint8_t hash[SHA256_LEN];
	size_t len;
	static struct rsp r; /* too big for the stack */

	len = build_image(img, own_vid, own_cid, hash);
	upload(img, len);

	ARRAY_FOR_EACH(states, i) {
		sm_update_force(states[i]);

		upload_chunk(img, IMG_CHUNK, 0, len, &r);
		zassert_true(r.has_rc && r.rc == MGMT_ERR_EBADSTATE, "upload in %s",
			     sm_state_str(states[i]));

		image_state_write(hash, false, &r);
		zassert_true(r.has_rc && r.rc == MGMT_ERR_EBADSTATE, "test in %s",
			     sm_state_str(states[i]));

		image_erase(&r);
		zassert_true(r.has_rc && r.rc == MGMT_ERR_EBADSTATE, "erase in %s",
			     sm_state_str(states[i]));
	}

	zassert_equal(mcuboot_swap_type(), BOOT_SWAP_TYPE_NONE, "marked while armed");

	/* Every refused request ended its hold: back on the pad it arms. */
	sm_update_force(SM_IDLE);
	assert_image("confirmed");
	zassert_equal(try_arm(), SM_ARMED);
}

/** Image reads are what a ground tool watches with: allowed in flight. */
ZTEST(aurora_mgmt, test_image_list_allowed_in_flight)
{
	static struct rsp r; /* too big for the stack */

	sm_update_force(SM_BOOST);
	smp_xfer(MGMT_OP_READ, MGMT_GROUP_ID_IMAGE, IMG_MGMT_ID_STATE, empty_map,
		 sizeof(empty_map), &r);
	assert_ok(&r);
	zassert_equal(sm_get_state(), SM_BOOST);
}

/** A new upload over a pending image cancels the swap, and arming works. */
ZTEST(aurora_mgmt, test_image_upload_cancels_pending)
{
	static uint8_t img[1024];
	uint8_t hash[SHA256_LEN];
	static struct rsp r; /* too big for the stack */

	upload(img, build_image(img, own_vid, own_cid, hash));
	image_state_write(hash, false, &r);
	assert_ok(&r);
	assert_image("pending");

	upload(img, build_image(img, own_vid, own_cid, hash));
	assert_image("confirmed");
	zassert_equal(try_arm(), SM_ARMED);
}
