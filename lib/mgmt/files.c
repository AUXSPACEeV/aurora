/**
 * @file files.c
 * @brief Read-only SMP access to the log directories.
 *
 * MCUmgr's file group (fs_mgmt) downloads files, but would also upload them
 * and read any path on the card.  Its access hook limits it here to reading
 * files directly inside the exposed log directories.  fs_mgmt cannot list a
 * directory, so the aurora "files" command does that.
 *
 * Whether the card may be touched at all is not decided here: the flight
 * lock refuses all of it unless the vehicle is on the ground.
 *
 * Copyright (c) 2026 Auxspace e.V.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <string.h>

#include <zcbor_decode.h>
#include <zcbor_encode.h>
#include <zephyr/fs/fs.h>
#include <zephyr/logging/log.h>
/* fs_mgmt_callbacks.h uses the event macros without including them. */
#include <zephyr/mgmt/mcumgr/mgmt/callbacks.h>
#include <zephyr/mgmt/mcumgr/grp/fs_mgmt/fs_mgmt_callbacks.h>
#include <zephyr/mgmt/mcumgr/mgmt/handlers.h>
#include <zephyr/mgmt/mcumgr/mgmt/mgmt.h>
#include <zephyr/mgmt/mcumgr/smp/smp.h>
#include <zephyr/sys/util.h>

#include <mgmt/mcumgr/util/zcbor_bulk.h>

#include <aurora/lib/mgmt.h>

#include "aurora_mgmt_internal.h"

LOG_MODULE_DECLARE(aurora_mgmt, CONFIG_AURORA_MGMT_LOG_LEVEL);

/** Exposed directories; Kconfig leaves the unused ones empty. */
static const char *const dirs[] = {
	CONFIG_AURORA_MGMT_FILES_DATA_DIR,
	CONFIG_AURORA_MGMT_FILES_AUDIT_DIR,
	CONFIG_AURORA_MGMT_FILES_LOG_DIR,
};

/** Longest directory path a request may name. */
#define DIR_MAX_LEN 64

/** Room one more list entry needs besides its name, and "next" after it. */
#define ENTRY_OVERHEAD 48

static const char *find_dir(const char *path, size_t len)
{
	for (size_t i = 0; i < ARRAY_SIZE(dirs); i++) {
		if (dirs[i][0] != '\0' && strlen(dirs[i]) == len &&
		    strncmp(dirs[i], path, len) == 0) {
			return dirs[i];
		}
	}

	return NULL;
}

/* aurora_mgmt_file_readable - see mgmt.h */
bool aurora_mgmt_file_readable(const char *path)
{
	const char *name = strrchr(path, '/');

	/* Directly inside an exposed directory: no subdirectories, so no
	 * ".." either.
	 */
	return name != NULL && name[1] != '\0' && strcmp(name, "/.") != 0 &&
	       strcmp(name, "/..") != 0 && find_dir(path, name - path) != NULL;
}

/*-----------------------------------------------------------
 * fs_mgmt access hook
 *----------------------------------------------------------*/

static enum mgmt_cb_return fs_access_cb(uint32_t event, enum mgmt_cb_return prev_status,
					int32_t *rc, uint16_t *group, bool *abort_more,
					void *data, size_t data_size)
{
	const struct fs_mgmt_file_access *fa = data;

	ARG_UNUSED(group);
	ARG_UNUSED(abort_more);

	if (event != MGMT_EVT_OP_FS_MGMT_FILE_ACCESS || prev_status != MGMT_CB_OK ||
	    data_size != sizeof(*fa)) {
		return MGMT_CB_OK;
	}

	if (fa->access != FS_MGMT_FILE_ACCESS_WRITE && aurora_mgmt_file_readable(fa->filename)) {
		return MGMT_CB_OK;
	}

	LOG_WRN("refused SMP %s of %s",
		fa->access == FS_MGMT_FILE_ACCESS_WRITE ? "upload" : "read", fa->filename);
	*rc = MGMT_ERR_EACCESSDENIED;

	return MGMT_CB_ERROR_RC;
}

static struct mgmt_callback fs_access = {
	.callback = fs_access_cb,
	.event_id = MGMT_EVT_OP_FS_MGMT_FILE_ACCESS,
};

static void fs_access_register(void)
{
	mgmt_callback_register(&fs_access);
}

MCUMGR_HANDLER_DEFINE(aurora_fs_access, fs_access_register);

/*-----------------------------------------------------------
 * files command
 *----------------------------------------------------------*/

static int list_dirs(zcbor_state_t *zse)
{
	bool ok = zcbor_tstr_put_lit(zse, "dirs") &&
		  zcbor_list_start_encode(zse, ARRAY_SIZE(dirs));

	for (size_t i = 0; ok && i < ARRAY_SIZE(dirs); i++) {
		if (dirs[i][0] != '\0') {
			ok = zcbor_tstr_put_term(zse, dirs[i], DIR_MAX_LEN);
		}
	}

	ok = ok && zcbor_list_end_encode(zse, ARRAY_SIZE(dirs));

	return ok ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
}

/**
 * @brief List the files of @p dir from entry @p start on.
 *
 * As many entries as fit into the response; "next" is the entry to ask for
 * next, and is left out once the directory is complete.  Indices are those
 * of the directory as it is read, so a file created or deleted between two
 * pages can shift the rest by one.
 */
static int list_files(zcbor_state_t *zse, const char *dir, uint32_t start)
{
	struct fs_dirent entry;
	struct fs_dir_t d;
	uint32_t index = 0;
	bool more = false;
	bool opened;
	bool ok;
	int err;

	fs_dir_t_init(&d);
	err = fs_opendir(&d, dir);
	opened = (err == 0);

	ok = zcbor_tstr_put_lit(zse, "files") && zcbor_list_start_encode(zse, UINT8_MAX);

	/* A directory nobody has written to yet is just empty. */
	while (ok && err == 0) {
		err = fs_readdir(&d, &entry);
		if (err != 0 || entry.name[0] == '\0') {
			break;
		}
		if (entry.type != FS_DIR_ENTRY_FILE) {
			continue;
		}
		if (index++ < start) {
			continue;
		}

		size_t name_len = strlen(entry.name);

		if ((size_t)(zse->payload_end - zse->payload) < name_len + ENTRY_OVERHEAD) {
			more = true;
			index--;
			break;
		}

		ok = zcbor_map_start_encode(zse, 2) &&
		     zcbor_tstr_put_lit(zse, "name") &&
		     zcbor_tstr_encode_ptr(zse, entry.name, name_len) &&
		     zcbor_tstr_put_lit(zse, "size") &&
		     zcbor_uint64_put(zse, entry.size) &&
		     zcbor_map_end_encode(zse, 2);
	}

	if (opened) {
		(void)fs_closedir(&d);
	}

	ok = ok && zcbor_list_end_encode(zse, UINT8_MAX);
	if (ok && more) {
		ok = zcbor_tstr_put_lit(zse, "next") && zcbor_uint32_put(zse, index);
	}

	if (!ok) {
		return MGMT_ERR_EMSGSIZE;
	}
	if (err != 0 && err != -ENOENT) {
		LOG_ERR("listing %s failed (%d)", dir, err);
		return MGMT_ERR_EUNKNOWN;
	}

	return MGMT_ERR_EOK;
}

/* aurora_mgmt_files_read - see aurora_mgmt_internal.h */
int aurora_mgmt_files_read(struct smp_streamer *ctxt)
{
	zcbor_state_t *zsd = ctxt->reader->zs;
	zcbor_state_t *zse = ctxt->writer->zs;
	struct zcbor_string dir = { 0 };
	uint32_t start = 0;
	size_t decoded;
	const char *found;

	struct zcbor_map_decode_key_val req[] = {
		ZCBOR_MAP_DECODE_KEY_DECODER("dir", zcbor_tstr_decode, &dir),
		ZCBOR_MAP_DECODE_KEY_DECODER("start", zcbor_uint32_decode, &start),
	};

	if (zcbor_map_decode_bulk(zsd, req, ARRAY_SIZE(req), &decoded) != 0) {
		return MGMT_ERR_EINVAL;
	}

	if (dir.len == 0) {
		return list_dirs(zse);
	}

	found = find_dir((const char *)dir.value, dir.len);
	if (found == NULL) {
		return MGMT_ERR_EACCESSDENIED;
	}

	return list_files(zse, found, start);
}
