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

#include <string.h>

#include <zcbor_decode.h>
#include <zcbor_encode.h>
/* os_mgmt.h uses BIT() without including it. */
#include <zephyr/sys/util.h>
#include <zephyr/mgmt/mcumgr/grp/os_mgmt/os_mgmt.h>
#include <zephyr/mgmt/mcumgr/mgmt/mgmt.h>
#include <zephyr/mgmt/mcumgr/smp/smp.h>
#include <zephyr/mgmt/mcumgr/transport/smp_dummy.h>
#include <zephyr/net_buf.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/ztest.h>

#include <aurora/lib/mgmt.h>
#include <aurora/lib/state/config.h>
#include <aurora/lib/state/state.h>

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
	bool has_writable;
	bool writable;
	bool in_flight;

	struct sm_thresholds values;
	size_t n_values;

	size_t n_fields;
	int32_t t_m_default;

	bool has_echo;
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
		} else if (key_is(&key, "writable")) {
			ok = zcbor_bool_decode(zsd, &r->writable);
			r->has_writable = true;
		} else if (key_is(&key, "in_flight")) {
			ok = zcbor_bool_decode(zsd, &r->in_flight);
		} else if (key_is(&key, "values")) {
			ok = decode_values(zsd, r);
		} else if (key_is(&key, "fields")) {
			ok = decode_fields(zsd, r);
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
	static uint8_t pkt[SMP_HDR_LEN + 256];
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

static void mgmt_before(void *fixture)
{
	ARG_UNUSED(fixture);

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
