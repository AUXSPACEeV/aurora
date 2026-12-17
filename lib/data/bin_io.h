/*
 * Copyright (c) 2026 Auxspace e.V.
 * SPDX-License-Identifier: Apache-2.0
 *
 * Backend-private IO surface used by convert.c.  Exactly one of
 * fmt_bin.c (flash backend) or fmt_bin_disk.c (disk backend) is built
 * into a given image; that file provides these symbols.
 *
 * The converter never assumes a specific underlying medium; it only
 * needs sized random reads and a known total region size.
 */

#ifndef AURORA_LIB_DATA_BIN_IO_H_
#define AURORA_LIB_DATA_BIN_IO_H_

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/types.h>

#include <zephyr/sys/util.h>

#include <aurora/lib/data_logger.h>

/**
 * Turn a freshly initialised frame (header only, rest 0xFF) into a
 * metadata frame carrying @p text.  Shared by the three bin backends so
 * they agree on the layout convert.c reads back.
 *
 * @return Bytes of the frame now in use: header + text + NUL, rounded up
 *         to a whole record so the flash backend's write stays aligned.
 */
static inline size_t bin_meta_fill(uint8_t *frame, size_t frame_size,
				   const char *text)
{
	struct aurora_bin_frame_header *h =
		(struct aurora_bin_frame_header *)frame;
	const size_t hdr = sizeof(*h);
	const size_t len = MIN(strlen(text), frame_size - hdr - 1U);

	h->flags |= AURORA_BIN_FRAME_FLAG_META;
	memcpy(frame + hdr, text, len);
	frame[hdr + len] = '\0';

	/* The payload is a whole number of records (BUILD_ASSERT in each
	 * backend), so rounding up cannot run past the frame end.
	 */
	const size_t rec = sizeof(struct aurora_bin_record);

	return hdr + ((len + 1U + rec - 1U) / rec) * rec;
}

/**
 * Encode @p dp as the record at @p rec of a frame whose header says
 * @p base_ts_ns.  Shared by the three bin backends; the inverse is
 * bin_record_decode().
 */
static inline void bin_record_encode(struct aurora_bin_record *rec,
				     const struct datapoint *dp,
				     uint64_t base_ts_ns)
{
	/* A datapoint captured before the frame was opened gets the frame
	 * start: the delta is unsigned.  SM audit records keep their exact
	 * time in the payload (see aurora_bin_sm_audit).
	 */
	uint64_t delta_ns = dp->timestamp_ns >= base_ts_ns
		? dp->timestamp_ns - base_ts_ns : 0;

	rec->type          = (uint8_t)dp->type;
	rec->channel_count = dp->channel_count;
	rec->flags         = 0;
	rec->sm_state      = DL_SM_STATE_NONE;
	rec->ts_delta_us   = (uint32_t)(delta_ns / 1000U);

	if (dp->flags & DP_FLAG_SM_STATE) {
		rec->flags   |= AURORA_BIN_REC_FLAG_SM_STATE;
		rec->sm_state = dp->sm_state;
	}

	if (dp->type == AURORA_DATA_SM_AUDIT) {
		rec->channel_count = 0;
		memset(&rec->sm_audit, 0, sizeof(rec->sm_audit));
		rec->sm_audit.kind  = dp->sm_audit.kind;
		rec->sm_audit.from  = dp->sm_audit.from;
		rec->sm_audit.to    = dp->sm_audit.to;
		rec->sm_audit.event = dp->sm_audit.event;
		rec->sm_audit.seq   = dp->sm_audit.seq;
		rec->sm_audit.ts_ns = dp->timestamp_ns;
		return;
	}

	for (int i = 0; i < DP_MAX_CHANNELS; i++) {
		if (i < dp->channel_count) {
			rec->channels[i].val1 = dp->channels[i].val1;
			rec->channels[i].val2 = dp->channels[i].val2;
		} else {
			rec->channels[i].val1 = 0;
			rec->channels[i].val2 = 0;
		}
	}
}

/** Decode a record written by bin_record_encode() back into @p dp. */
static inline void bin_record_decode(const struct aurora_bin_record *rec,
				     uint64_t base_ts_ns,
				     struct datapoint *dp)
{
	memset(dp, 0, sizeof(*dp));
	dp->timestamp_ns  = base_ts_ns + (uint64_t)rec->ts_delta_us * 1000ULL;
	dp->type          = (enum aurora_data)rec->type;
	dp->channel_count = rec->channel_count;
	dp->sm_state      = DL_SM_STATE_NONE;

	if (rec->flags & AURORA_BIN_REC_FLAG_SM_STATE) {
		dp->flags   |= DP_FLAG_SM_STATE;
		dp->sm_state = rec->sm_state;
	}

	if (dp->type == AURORA_DATA_SM_AUDIT) {
		dp->timestamp_ns       = rec->sm_audit.ts_ns;
		dp->channel_count      = 0;
		dp->sm_audit.kind      = rec->sm_audit.kind;
		dp->sm_audit.from      = rec->sm_audit.from;
		dp->sm_audit.to        = rec->sm_audit.to;
		dp->sm_audit.event     = rec->sm_audit.event;
		dp->sm_audit.seq       = rec->sm_audit.seq;
		return;
	}

	for (int i = 0; i < DP_MAX_CHANNELS; i++) {
		dp->channels[i].val1 = rec->channels[i].val1;
		dp->channels[i].val2 = rec->channels[i].val2;
	}
}

/**
 * Open the underlying medium for converter reads.  Idempotent with
 * respect to the writer; conversion is only invoked after the live
 * logger has been closed, so there is no concurrent access.
 */
int bin_io_open(void);

/** Release any resources acquired by bin_io_open(). */
int bin_io_close(void);

/**
 * Read @p len bytes starting at byte offset @p off into @p buf.  Both
 * @p off and @p len are guaranteed to be multiples of the frame size,
 * so disk-style backends can translate cleanly to sector-aligned reads.
 */
int bin_io_read(off_t off, void *buf, size_t len);

/** Total size of the flight-log region in bytes. */
size_t bin_io_total_size(void);

/**
 * Optional fast path for locating the start of the captured window.
 *
 * Backends whose on-storage layout makes the window start trivially
 * known (e.g. the disk backend writes purely linearly from offset 0,
 * so slot 0 is always the start of the most recent flight) implement
 * this and return 0 with the outputs filled in.  Backends without a
 * cheap shortcut (e.g. the circular flash backend) return -ENOTSUP
 * and the converter falls back to scanning every slot.
 *
 * Returning -ENOENT means the backend looked but found no valid
 * frame and the converter should treat the log as empty.  Other
 * negative values are propagated as read errors.
 */
int bin_io_window_start_hint(off_t *out_offset,
			     uint32_t *out_seq,
			     uint64_t *out_flight_id);

#endif /* AURORA_LIB_DATA_BIN_IO_H_ */
