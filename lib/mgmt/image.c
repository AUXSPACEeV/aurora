/**
 * @file image.c
 * @brief Guard rails around MCUmgr's image group (firmware update).
 *
 * - Board ID: before an image is marked for its trial boot, its UUID TLVs
 *   (imgtool --vid / --cid) have to match this firmware's own.  An image
 *   for another board or board revision, or one without an ID, is refused.
 * - Arm gate: every image write holds the state machine in IDLE while it
 *   runs (taken by the flight lock, see flight_lock.c), and the cached boot
 *   status is refreshed when any image command finishes.
 *
 * img_mgmt has no hook between a "test" request and writing the pending
 * flag, and the command hook does not see the request (neither "test" nor
 * "confirm", nor the hash), so the board check runs on every image state
 * write, except right after a swap:
 *
 * - With one image and two slots, "test" can only target the other slot
 *   (testing the active slot is refused), so that slot is what gets checked.
 * - Right after MCUboot swapped in a test image (swap type REVERT: the other
 *   slot holds the image to revert to), img_mgmt refuses "test" and only
 *   "confirm" of the running image can succeed.  That one passes unchecked,
 *   so a trial image can always be confirmed.
 * - Otherwise "confirm" without a hash changes nothing (the running image
 *   is confirmed), and confirming the other slot is turned off
 *   (MCUMGR_GRP_IMG_ALLOW_CONFIRM_NON_ACTIVE_SLOT, enforced below), so a
 *   refused confirm costs nothing.  An image that is unconfirmed without a
 *   swap (flashed with imgtool --pad) is checked too: img_mgmt would let a
 *   "test" through there.
 *
 * Copyright (c) 2026 Auxspace e.V.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <ctype.h>
#include <string.h>

#include <zephyr/dfu/mcuboot.h>
#include <zephyr/logging/log.h>
#include <zephyr/mgmt/mcumgr/grp/img_mgmt/img_mgmt.h>
#include <zephyr/mgmt/mcumgr/mgmt/callbacks.h>
#include <zephyr/mgmt/mcumgr/mgmt/handlers.h>
#include <zephyr/mgmt/mcumgr/mgmt/mgmt.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/byteorder.h>

#include <bootutil/bootutil_public.h>

#include <aurora/lib/mgmt.h>
#include <aurora/lib/state/image.h>

#include "aurora_mgmt_internal.h"

LOG_MODULE_DECLARE(aurora_mgmt, CONFIG_AURORA_MGMT_LOG_LEVEL);

/* Every new image has to go through a trial boot that Skywatch confirms. */
BUILD_ASSERT(!IS_ENABLED(CONFIG_MCUMGR_GRP_IMG_ALLOW_CONFIRM_NON_ACTIVE_SLOT),
	     "confirming the other slot would skip the trial boot and the board check");
BUILD_ASSERT(!IS_ENABLED(CONFIG_MCUMGR_GRP_IMG_ALLOW_CONFIRM_NON_ACTIVE_IMAGE_SECONDARY),
	     "confirming another image's slot would skip the trial boot");
/* "mcuboot request_upgrade" would mark an image behind the flight lock. */
BUILD_ASSERT(!IS_ENABLED(CONFIG_MCUBOOT_SHELL),
	     "the MCUboot shell bypasses the flight lock and the board check");
BUILD_ASSERT(CONFIG_MCUMGR_GRP_IMG_UPDATABLE_IMAGE_NUMBER == 1,
	     "the board check assumes one image in two slots");

/* MCUboot's on-flash image format (bootutil/image.h, via img_mgmt.h) is
 * little endian; read field by field rather than through its packed structs.
 */
#define UUID_LEN 16U

/** Offsets into struct image_header. */
#define HDR_OFF_MAGIC      0U
#define HDR_OFF_HDR_SIZE   8U
#define HDR_OFF_PROT_SIZE  10U
#define HDR_OFF_IMG_SIZE   12U

/** @brief What the other slot holds, as far as the board check cares. */
enum board_id {
	BOARD_ID_NO_IMAGE,  /**< No image header: img_mgmt reports its own error. */
	BOARD_ID_MATCH,     /**< Both UUIDs are this board's. */
	BOARD_ID_MISSING,   /**< No (or incomplete) UUID TLVs. */
	BOARD_ID_MISMATCH,  /**< Built for another board or revision. */
};

/**
 * @brief Parse a raw UUID ("12345678-1234-..." or 32 hex digits).
 *
 * @retval true on success.
 */
static bool uuid_parse(const char *s, uint8_t out[UUID_LEN])
{
	size_t n = 0;

	for (; *s != '\0'; s++) {
		if (*s == '-') {
			continue;
		}
		if (!isxdigit((unsigned char)*s) || n >= 2 * UUID_LEN) {
			return false;
		}

		uint8_t nibble = (uint8_t)(isdigit((unsigned char)*s)
				 ? *s - '0' : (tolower((unsigned char)*s) - 'a' + 10));

		if (n % 2 == 0) {
			out[n / 2] = (uint8_t)(nibble << 4);
		} else {
			out[n / 2] |= nibble;
		}
		n++;
	}

	return n == 2 * UUID_LEN;
}

/** @brief Read the board ID of the image in @p fa, starting at @p off. */
static enum board_id read_board_id(const struct flash_area *fa, size_t off,
				   uint8_t vid[UUID_LEN], uint8_t cid[UUID_LEN])
{
	uint8_t hdr[IMAGE_HEADER_SIZE];
	uint8_t tlv[4];
	bool have_vid = false;
	bool have_cid = false;
	size_t tlv_off;
	size_t end;

	if (flash_area_read(fa, off, hdr, sizeof(hdr)) != 0 ||
	    sys_get_le32(&hdr[HDR_OFF_MAGIC]) != IMAGE_MAGIC) {
		return BOARD_ID_NO_IMAGE;
	}

	uint16_t prot_size = sys_get_le16(&hdr[HDR_OFF_PROT_SIZE]);

	tlv_off = off + sys_get_le16(&hdr[HDR_OFF_HDR_SIZE]) +
		  sys_get_le32(&hdr[HDR_OFF_IMG_SIZE]);
	end = tlv_off + prot_size;

	/* The UUIDs are protected TLVs: no protected area, no ID. */
	if (prot_size < sizeof(tlv) || end > fa->fa_size || end < tlv_off ||
	    flash_area_read(fa, tlv_off, tlv, sizeof(tlv)) != 0 ||
	    sys_get_le16(&tlv[0]) != IMAGE_TLV_PROT_INFO_MAGIC ||
	    sys_get_le16(&tlv[2]) != prot_size) {
		return BOARD_ID_MISSING;
	}

	for (tlv_off += sizeof(tlv); tlv_off + sizeof(tlv) <= end;) {
		if (flash_area_read(fa, tlv_off, tlv, sizeof(tlv)) != 0) {
			return BOARD_ID_MISSING;
		}

		uint16_t type = sys_get_le16(&tlv[0]);
		uint16_t len = sys_get_le16(&tlv[2]);
		uint8_t *dst = NULL;

		tlv_off += sizeof(tlv);
		if (tlv_off + len > end) {
			return BOARD_ID_MISSING;
		}

		if (len == UUID_LEN && type == IMAGE_TLV_UUID_VID) {
			dst = vid;
			have_vid = true;
		} else if (len == UUID_LEN && type == IMAGE_TLV_UUID_CID) {
			dst = cid;
			have_cid = true;
		}

		if (dst != NULL && flash_area_read(fa, tlv_off, dst, UUID_LEN) != 0) {
			return BOARD_ID_MISSING;
		}

		tlv_off += len;
	}

	return (have_vid && have_cid) ? BOARD_ID_MATCH : BOARD_ID_MISSING;
}

/** @brief Compare the board ID of the image in the other slot with ours. */
static enum board_id check_other_slot(void)
{
	static const char *const own[2] = {
		CONFIG_AURORA_MGMT_IMAGE_VID, CONFIG_AURORA_MGMT_IMAGE_CID,
	};
	uint8_t want[2][UUID_LEN];
	uint8_t got[2][UUID_LEN];
	const struct flash_area *fa;
	enum board_id id;
	uint8_t area;

	for (size_t i = 0; i < ARRAY_SIZE(own); i++) {
		if (!uuid_parse(own[i], want[i])) {
			/* lib/mgmt/CMakeLists.txt rejects such a build. */
			LOG_ERR("this firmware has no valid board ID");
			return BOARD_ID_MISMATCH;
		}
	}

	area = img_mgmt_active_slot(0) == 0 ? PARTITION_ID(slot1_partition)
					    : PARTITION_ID(slot0_partition);

	if (flash_area_open(area, &fa) != 0) {
		return BOARD_ID_NO_IMAGE;
	}

	id = read_board_id(fa, boot_get_image_start_offset(area), got[0], got[1]);
	flash_area_close(fa);

	if (id != BOARD_ID_MATCH) {
		return id;
	}

	return (memcmp(got[0], want[0], UUID_LEN) == 0 &&
		memcmp(got[1], want[1], UUID_LEN) == 0) ? BOARD_ID_MATCH : BOARD_ID_MISMATCH;
}

/* aurora_mgmt_image_check - see aurora_mgmt_internal.h */
bool aurora_mgmt_image_check(const struct mgmt_evt_op_cmd_arg *cmd, int32_t *rc,
			     uint16_t *group)
{
	if (cmd->group != MGMT_GROUP_ID_IMAGE || cmd->op != MGMT_OP_WRITE ||
	    cmd->id != IMG_MGMT_ID_STATE) {
		return true;
	}

	/* Right after a swap only "confirm" can succeed, see the file comment. */
	if (mcuboot_swap_type() == BOOT_SWAP_TYPE_REVERT) {
		return true;
	}

	switch (check_other_slot()) {
	case BOARD_ID_NO_IMAGE:
	case BOARD_ID_MATCH:
		return true;
	case BOARD_ID_MISSING:
		LOG_WRN("refused image state write: the image has no board ID");
		*rc = AURORA_MGMT_ERR_IMAGE_NO_BOARD_ID;
		break;
	case BOARD_ID_MISMATCH:
	default:
		LOG_WRN("refused image state write: the image is for another board");
		*rc = AURORA_MGMT_ERR_IMAGE_WRONG_BOARD;
		break;
	}

	*group = AURORA_MGMT_GROUP_ID;

	return false;
}

/** @brief Refresh the boot status and end the hold once an image command is done. */
static enum mgmt_cb_return image_done_cb(uint32_t event, enum mgmt_cb_return prev_status,
					 int32_t *rc, uint16_t *group, bool *abort_more,
					 void *data, size_t data_size)
{
	const struct mgmt_evt_op_cmd_arg *cmd = data;

	ARG_UNUSED(prev_status);
	ARG_UNUSED(rc);
	ARG_UNUSED(group);
	ARG_UNUSED(abort_more);

	/* Also after a refused request: the hold was taken all the same. */
	if (event == MGMT_EVT_OP_CMD_DONE && data_size == sizeof(*cmd) &&
	    cmd->group == MGMT_GROUP_ID_IMAGE) {
		sm_image_release();
	}

	return MGMT_CB_OK;
}

static struct mgmt_callback image_done = {
	.callback = image_done_cb,
	.event_id = MGMT_EVT_OP_CMD_DONE,
};

static void image_register(void)
{
	mgmt_callback_register(&image_done);
}

MCUMGR_HANDLER_DEFINE(aurora_image, image_register);
