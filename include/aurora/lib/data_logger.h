/*
 * Copyright (c) 2026 Auxspace e.V.
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AURORA_LIB_DATA_LOGGER_H_
#define AURORA_LIB_DATA_LOGGER_H_

#include <stddef.h>
#include <zephyr/drivers/sensor.h>

/**
 * @defgroup lib_data_logger Data Logger
 * @ingroup lib
 * @{
 *
 * @brief Format-agnostic telemetry data logger for flight/sensor applications.
 *
 * Sensor readings are captured as @ref datapoint and serialised through a
 * pluggable formatter backend (vtable pattern).  The public API is identical
 * regardless of the chosen output format.
 *
 * Typical usage:
 * @code
 *   static struct data_logger logger;
 *   data_logger_init(&logger, "flight");
 *   data_logger_log(&dp);
 *   data_logger_flush(&logger);
 *   data_logger_close(&logger);
 * @endcode
 */

/** Maximum number of sensor channels carried by a single datapoint. */
#define DP_MAX_CHANNELS 3

/**
 * @brief Sensor group identifier.
 *
 * Always add new entries **before** @c AURORA_DATA_COUNT so that the count
 * stays accurate and array-based tables remain valid.
 */
enum aurora_data {
	AURORA_DATA_BARO,          /**< Barometer: [0] temperature, [1] pressure                  */
	AURORA_DATA_IMU_ACCEL,     /**< Accelerometer: [0] x, [1] y, [2] z                        */
	AURORA_DATA_IMU_GYRO,      /**< Gyroscope:     [0] x, [1] y, [2] z                        */
	AURORA_DATA_IMU_MAG,       /**< Magnetometer:  [0] x, [1] y, [2]  z                       */
	AURORA_DATA_SM_KINEMATICS, /**< SM inputs: [0] accel, [1] accel_vert                      */
	AURORA_DATA_SM_POSE,       /**< SM Pose: [0] velocity, [1] altitude                       */
	AURORA_DATA_ORIENTATION,   /**< Orientation: [0] yaw, [1] pitch, [2] roll                 */
	AURORA_DATA_VBAT,          /**< Battery: [0] voltage                                      */
	AURORA_DATA_SM_AUDIT,      /**< SM transition/event, see dl_sm_audit                      */
	AURORA_DATA_KF_DIAG,       /**< KF Diag: [0] innovation, [1] P[0][0], [2] P[1][1]         */
	AURORA_DATA_KF_INNO,       /**< KF Inno: [0] Inno. y, [1] Inno. cov. S, [2] accepted? y/n */
	AURORA_DATA_COUNT,         /**< Sentinel — do not use as a type                           */
};

/** @ref datapoint::sm_state holds no state. */
#define DL_SM_STATE_NONE 0xFFU

/** Bit in @ref datapoint::flags that marks @c sm_state as valid. */
#define DP_FLAG_SM_STATE 0x01U

/** Kind of a state machine audit entry (@ref dl_sm_audit::kind). */
enum dl_sm_audit_kind {
	DL_SM_AUDIT_TRANSITION = 0, /**< @c from changed to @c to             */
	DL_SM_AUDIT_EVENT = 1,      /**< @c event happened in state @c to     */
};

/**
 * @brief State machine audit entry, as the data logger stores it.
 *
 * States and events are the state machine's own enum values; the logger
 * only stores them.  Text output asks @ref data_logger_sm_state_name and
 * @ref data_logger_sm_event_name for their names.
 */
struct dl_sm_audit {
	uint8_t kind;   /**< @ref dl_sm_audit_kind                                */
	uint8_t from;   /**< State before (transition) or current state (event)   */
	uint8_t to;     /**< State after; equals @c from for an event             */
	uint8_t reserved;
	uint16_t event; /**< Event id, for @ref DL_SM_AUDIT_EVENT                 */
	uint16_t reserved2;
	uint32_t seq;   /**< Counts every entry since boot; a gap means lost ones */
};

/**
 * @brief Flat telemetry data point.
 *
 * Carries a timestamp, sensor-group type, the number of valid channels, and
 * up to @ref DP_MAX_CHANNELS raw Zephyr @c sensor_value readings, or, for
 * @ref AURORA_DATA_SM_AUDIT, a state machine audit entry.
 *
 * @ref log_enqueue stamps every datapoint with the state machine state it
 * was captured in (@c sm_state, flagged by @ref DP_FLAG_SM_STATE), so each
 * measurement carries its flight phase without a lookup.
 */
struct datapoint {
	uint64_t timestamp_ns;                         /**< ns since launch           */
	enum aurora_data type;                         /**< Sensor group              */
	uint8_t channel_count;                         /**< Valid entries in channels */
	uint8_t flags;                                 /**< DP_FLAG_*                 */
	uint8_t sm_state;                              /**< See DP_FLAG_SM_STATE      */
	union {
		struct sensor_value channels[DP_MAX_CHANNELS]; /**< Channel readings */
		struct dl_sm_audit sm_audit;           /**< AURORA_DATA_SM_AUDIT only */
	};
};

/** Forward declaration (needed by formatter callbacks). */
struct data_logger;

/**
 * @brief Lifecycle events the upstream application can deliver to a
 *        formatter via @ref data_logger_event.
 *
 * The @ref lib_data_logger_bin formatter uses these to switch from
 * circular pre-boost capture to linear "freeze" mode at BOOST and to
 * mark the end of the recorded flight at LANDED.  Other formatters may
 * ignore them.
 */
enum data_logger_event {
	DLE_BOOST,	/**< Boost detected; freeze the ring forward from here. */
	DLE_LANDED,	/**< Landed; the post-landed pad window starts now.     */
};

/**
 * @brief Formatter vtable.
 *
 * Implement all mandatory callbacks and export a
 * @c const @c struct @c data_logger_formatter to create a new backend.
 *
 * Every callback receives the logger instance so it can reach its opaque
 * context via @c logger->ctx.  Return 0 on success, negative errno on
 * failure.
 */
struct data_logger_formatter {
	/** Open the output file and allocate formatter context into logger->ctx. */
	int (*init)(struct data_logger *logger, const char *path);

	/** Write the format-specific preamble (e.g. CSV header row). */
	int (*write_header)(struct data_logger *logger);

	/** Serialise one datapoint to the output. */
	int (*write_datapoint)(struct data_logger *logger,
			       const struct datapoint *dp);

	/** Flush buffered data to storage. */
	int (*flush)(struct data_logger *logger);

	/** Finalise the file and free the formatter context. */
	int (*close)(struct data_logger *logger);

	/** Optional preparation before logging stop and fsync. */
	int (*stop)(struct data_logger *logger);

	/** Optional preparation to start logging. */
	int (*start)(struct data_logger *logger);

	/**
	 * Optional flight-lifecycle event hook (BOOST / LANDED).
	 *
	 * Called from @ref data_logger_event under the logger mutex.
	 * Formatters that don't care about transitions may leave this NULL.
	 */
	int (*on_event)(struct data_logger *logger, enum data_logger_event ev);

	/**
	 * Optional flight metadata hook.
	 *
	 * @p text is newline-separated @c key=value lines describing the
	 * flight (firmware, thresholds, calibration, ...).  Called from
	 * @ref data_logger_write_meta under the logger mutex, and by the
	 * converter for every metadata frame it reads back.  Formatters
	 * that have nowhere to put it may leave this NULL.
	 */
	int (*write_meta)(struct data_logger *logger, const char *text);

	/**
	 * @brief One file per boot session.
	 */
	bool append_mode;

	/** File suffix */
	char file_ext[8];

	/** Human-readable formatter name (e.g. "csv", "influx", "mock") */
	char name[8];
};

/**
 * @brief Formatter state.
 */
struct data_logger_state {
	/** Mutex for thread safety around I/O operations */
	struct k_mutex mutex;

	/** Data logger is running and logging (atomic for ISR access) */
	atomic_t running;

	/** True once @c mutex has been initialised.
	 * See @ref data_logger_init.
	 */
	bool mutex_ready;
};

/** Maximum length of a data logger name (including NUL). */
#define DATA_LOGGER_NAME_MAX 16

/** Maximum length of a data logger path (including NUL). */
#define DATA_LOGGER_PATH_MAX 64

/**
 * @brief Logger instance (caller-allocated, typically stack or static).
 */
struct data_logger {
	const struct data_logger_formatter *fmt; /**< Active formatter vtable  */
	struct data_logger_state state; /**< Formatter state. Never heap-allocated! */
	void *ctx;                               /**< Opaque formatter context */
	char name[DATA_LOGGER_NAME_MAX];        /**< Logger name (set by init) */
	char path[DATA_LOGGER_PATH_MAX];        /**< Full output path (set by init) */
};

/**
 * @brief Initialise a logger.
 *
 * The output file is placed at
 * @c CONFIG_DATA_LOGGER_BASE_PATH/[ @p filename ]_N.file_ext, where N is
 * a free rotation index and file_ext comes from @p fmt.  Calls
 * @c fmt->init then @c fmt->write_header.  On any failure the logger is
 * left in an invalid state and should not be used.
 *
 * @param logger    Caller-allocated logger instance.
 * @param filename  Base filename (without extension).
 * @param fmt       Formatter vtable (e.g. @c data_logger_bin_formatter).
 * @retval 0 on success, negative errno on failure.
 */
int data_logger_init(struct data_logger *logger, const char *filename,
		     const struct data_logger_formatter *fmt);

/**
 * @brief Report whether the raw flight-log disk came up at boot.
 *
 * Latched once by the flight-log-disk SYS_INIT bring-up (see
 * flight_log_disk_auto_format.c).
 * Consumed by the flight state machine as an arming precondition:
 * the vehicle must not arm and therefore must not fly or fire pyros,
 * if it cannot record the flight.
 * Only defined when @c CONFIG_DATA_LOGGER_DISK_AUTO_MKFS is enabled.
 *
 * @retval true  The flight-log disk is reachable (disk_access OK at boot).
 * @retval false The disk failed to initialise; arming should be inhibited.
 */
bool flight_log_online(void);

/**
 * @brief Set the default logger used by @ref data_logger_log.
 *
 * @param logger  Initialised logger instance (NULL to clear).
 */
void data_logger_set_default(struct data_logger *logger);

/**
 * @brief Log a datapoint to the default logger.
 *
 * Uses the logger previously registered with @ref data_logger_set_default.
 * Returns -ENODEV if no default logger has been set.
 *
 * @param dp  Datapoint to write.
 * @retval 0 on success, negative errno on failure.
 */
int data_logger_log(const struct datapoint *dp);

/**
 * @brief Serialise and store one datapoint to a specific logger.
 *
 * @param logger  Initialised logger instance.
 * @param dp      Datapoint to write.
 * @retval 0 on success, negative errno on failure.
 */
int data_logger_write(struct data_logger *logger, const struct datapoint *dp);

/**
 * @brief Flush buffered data to the underlying storage.
 *
 * @param logger  Initialised logger instance.
 * @retval 0 on success, negative errno on failure.
 */
int data_logger_flush(struct data_logger *logger);

/**
 * @brief Finalise the output file and release formatter resources.
 *
 * After this call @p logger is reset and must be re-initialised before use.
 *
 * @param logger  Initialised logger instance.
 * @retval 0 on success, negative errno on failure.
 */
int data_logger_close(struct data_logger *logger);

/**
 * @brief Temporary stop the data logger and flush the fs caches.
 *
 * After this call @p logger is stopped and must be re-started before use.
 *
 * @param logger  Initialised logger instance.
 * @retval 0 on success, negative errno on failure.
 */
int data_logger_stop(struct data_logger *logger);

/**
 * @brief Restart the data logger.
 *
 * After this call @p logger is started and running.
 *
 * @param logger  Initialized but stopped logger instance.
 * @retval 0 on success, negative errno on failure.
 */
int data_logger_start(struct data_logger *logger);

/**
 * @brief Deliver a flight-lifecycle event to the formatter.
 *
 * Dispatches to the formatter's optional @c on_event hook under the
 * logger mutex.  Formatters that do not implement the hook silently
 * accept the event.
 *
 * @param logger  Initialised logger instance.
 * @param ev      Event to deliver.
 * @retval 0 on success or no-op, negative errno on failure.
 */
int data_logger_event(struct data_logger *logger, enum data_logger_event ev);

/**
 * @brief Record a block of flight metadata.
 *
 * Dispatches to the formatter's optional @c write_meta hook under the
 * logger mutex.  The binary formatters store @p text in a frame of its own
 * (see @ref AURORA_BIN_FRAME_FLAG_META); the converter later writes it out
 * as @c # comment lines.
 *
 * @param logger  Initialised logger instance.
 * @param text    NUL-terminated @c key=value lines.  Truncated if it does
 *                not fit one frame.
 * @retval 0 on success.
 * @retval -ENOTSUP if the formatter has no @c write_meta hook.
 * @retval -errno on failure.
 */
int data_logger_write_meta(struct data_logger *logger, const char *text);

/**
 * @brief Return the human-readable name for an @ref aurora_data value.
 *
 * @param type  Sensor group identifier.
 * @return Null-terminated ASCII string, or @c "unknown" for out-of-range values.
 */
const char *data_logger_type_name(enum aurora_data type);

/* -------------------------------------------------------------------------- */
/*  State machine audit                                                       */
/* -------------------------------------------------------------------------- */

/**
 * @brief Record a state machine audit entry in the flight log.
 *
 * Called by the state machine for every transition and event.  The entry
 * also sets the state that @ref log_enqueue stamps on later datapoints.
 *
 * Entries wait in a small queue until a flight log is live: the log only
 * opens at arming, so the first entries it gets are the ones from before
 * that (boot, interlock, the arming transition itself).  When the queue is
 * full the oldest entry is dropped; @ref dl_sm_audit::seq shows the gap.
 *
 * Never blocks.  Safe from any thread.
 *
 * @param timestamp_ns When it happened (uptime, ns).
 * @param entry        The entry; @c seq is filled in here.
 */
void data_logger_sm_audit(uint64_t timestamp_ns, const struct dl_sm_audit *entry);

/**
 * @brief Name of a state machine state, for text output.
 *
 * Weak; the state machine library provides it.
 *
 * @return The name, or NULL if unknown.
 */
const char *data_logger_sm_state_name(uint8_t state);

/**
 * @brief Name of a state machine event, for text output.
 *
 * Weak; the state machine library provides it.
 *
 * @return The name, or NULL if unknown.
 */
const char *data_logger_sm_event_name(uint16_t event);

/**
 * @brief Write the name of @p state, or its number if it has none.
 *
 * For formatters.  Writes "" for @ref DL_SM_STATE_NONE.
 *
 * @return snprintf() result.
 */
int data_logger_sm_state_fmt(char *buf, size_t size, uint8_t state);

/* -------------------------------------------------------------------------- */
/*  Logger registry                                                           */
/* -------------------------------------------------------------------------- */

/**
 * @brief Callback type for @ref data_logger_foreach.
 *
 * @param logger  Registered logger instance.
 * @param user_data  Opaque context passed through from the caller.
 */
typedef void (*data_logger_cb_t)(struct data_logger *logger, void *user_data);

/**
 * @brief Iterate over all registered data loggers.
 *
 * @param cb         Callback invoked for each registered logger.
 * @param user_data  Opaque pointer forwarded to @p cb.
 */
void data_logger_foreach(data_logger_cb_t cb, void *user_data);

/**
 * @brief Look up a registered data logger by name.
 *
 * @param name  Logger name (as passed to @ref data_logger_init).
 * @return Pointer to the logger, or NULL if not found.
 */
struct data_logger *data_logger_get(const char *name);

/* -------------------------------------------------------------------------- */
/*  Built-in formatters                                                       */
/* -------------------------------------------------------------------------- */

#if defined(CONFIG_DATA_LOGGER_BIN)
/** Fixed-size binary formatter — live flight-time log (see @ref data_logger_bin). */
extern const struct data_logger_formatter data_logger_bin_formatter;
#endif

#if defined(CONFIG_DATA_LOGGER_CONVERT_CSV)
/** CSV formatter — conversion target. One header row, one row per datapoint. */
extern const struct data_logger_formatter data_logger_csv_formatter;
#endif

#if defined(CONFIG_DATA_LOGGER_CONVERT_INFLUX)
/** InfluxDB Line Protocol formatter — conversion target. */
extern const struct data_logger_formatter data_logger_influx_formatter;
#endif

#if defined(CONFIG_DATA_LOGGER_MOCK)
/** Mock formatter — provided by the test application. */
extern const struct data_logger_formatter data_logger_mock_formatter;
#endif

/* -------------------------------------------------------------------------- */
/*  Binary record layout (live flight-time log)                               */
/* -------------------------------------------------------------------------- */

/**
 * @defgroup lib_data_logger_bin Binary log format
 * @ingroup lib_data_logger
 * @{
 *
 * The flight-time log is written to a raw flash partition (no filesystem).
 * The partition is laid out as a sequence of fixed-size @b frames, each
 * sized to one flash erase block (@c CONFIG_DATA_LOGGER_BIN_FRAME_SIZE,
 * typically 4096 B).  Each frame begins with an @ref aurora_bin_frame_header
 * followed by densely packed @ref aurora_bin_record entries; any unused
 * bytes at the tail of a partially-filled frame remain in the erased
 * (0xFF) state.
 *
 * Records preserve the @c sensor_value channels @b losslessly so the host
 * can re-run filters and the state machine bit-exactly.  Per-record
 * timestamps are stored as a @c uint32_t µs delta from the frame's
 * @c base_ts_ns; nanosecond precision below 1 µs is dropped (the upstream
 * tick clock is already coarser than 1 µs on every supported target).
 *
 * A frame whose header carries @ref AURORA_BIN_FRAME_FLAG_META holds no
 * records.  Its payload is instead NUL-terminated text: newline-separated
 * @c key=value lines describing the flight, written once when the log is
 * opened (see @ref data_logger_write_meta).  It takes part in the @c seq
 * sequence like any other frame.
 *
 * State machine transitions and events are records of type
 * @ref AURORA_DATA_SM_AUDIT in the same stream (see
 * @ref aurora_bin_sm_audit), and every record carries the state it was
 * captured in (@ref AURORA_BIN_REC_FLAG_SM_STATE).  Both use space that
 * version 2 left reserved and zeroed, so the version is unchanged: older
 * logs simply have neither.
 *
 * All multi-byte integers are native little-endian.
 */

/** 4-byte magic string at the start of every frame. */
#define AURORA_BIN_FRAME_MAGIC "AURF"

/** Current binary format version (bumped from 1 → 2 for the frame layout). */
#define AURORA_BIN_VERSION 2U

/** Frame flag (see @ref aurora_bin_frame_header::flags): payload is metadata text. */
#define AURORA_BIN_FRAME_FLAG_META 0x0001U

/**
 * Frame flag (see @ref aurora_bin_frame_header::flags), set together with
 * @ref AURORA_BIN_FRAME_FLAG_META.  Marks a repeat of the flight's metadata that
 * the flash ring writes as the first post-boost frame, where it cannot be
 * overwritten.  Readers show it only when the window holds no earlier
 * metadata frame, i.e. when the original was overwritten.
 */
#define AURORA_BIN_FRAME_FLAG_META_COPY 0x0002U

/**
 * Per-frame header (32 bytes).
 *
 * @c flight_id: the flash ring counts it up from the highest id still on
 * flash, so the newest flight always has the highest one.  The disk and
 * file backends, which start each log at its first frame, use the uptime
 * in ns at arming.
 */
struct aurora_bin_frame_header {
	char     magic[4];        /**< @ref AURORA_BIN_FRAME_MAGIC */
	uint16_t version;         /**< @ref AURORA_BIN_VERSION */
	uint16_t flags;           /**< AURORA_BIN_FRAME_FLAG_*, else zero */
	uint32_t seq;             /**< Monotonic, starts at 0 each flight */
	uint64_t flight_id;       /**< Unique per flight; see above */
	uint64_t base_ts_ns;      /**< Absolute reference for record deltas */
	uint32_t reserved1;       /**< Zero (pad to 32 B / record alignment) */
} __packed;

/** Record flag (see @ref aurora_bin_record::flags): @c sm_state is valid. */
#define AURORA_BIN_REC_FLAG_SM_STATE 0x01U

/**
 * Payload of an @ref AURORA_DATA_SM_AUDIT record (24 bytes).
 *
 * Carries its own absolute timestamp: the entries that were waiting for the
 * log to open predate the frame they land in, which @c ts_delta_us cannot
 * express.  Readers take the time of these records from @c ts_ns.
 */
struct aurora_bin_sm_audit {
	uint8_t  kind;            /**< @ref dl_sm_audit_kind */
	uint8_t  from;            /**< @ref dl_sm_audit::from */
	uint8_t  to;              /**< @ref dl_sm_audit::to */
	uint8_t  reserved;        /**< Zero */
	uint16_t event;           /**< @ref dl_sm_audit::event */
	uint16_t reserved2;       /**< Zero */
	uint32_t seq;             /**< @ref dl_sm_audit::seq */
	uint32_t reserved3;       /**< Zero */
	uint64_t ts_ns;           /**< Absolute uptime, ns */
} __packed;

/**
 * Per-datapoint record (32 bytes). Channels are stored losslessly.
 *
 * @c flags and @c sm_state took the place of a zeroed reserved field, so a
 * log written before them reads as "no state recorded".
 */
struct aurora_bin_record {
	uint8_t  type;            /**< @ref aurora_data; 0xFF marks end-of-frame */
	uint8_t  channel_count;   /**< Valid channels in @c channels */
	uint8_t  flags;           /**< AURORA_BIN_REC_FLAG_*, else zero */
	uint8_t  sm_state;        /**< State machine state, see flags */
	uint32_t ts_delta_us;     /**< µs since this frame's base_ts_ns */
	union {
		struct {
			int32_t val1; /**< sensor_value.val1 (integer part) */
			int32_t val2; /**< sensor_value.val2 (µ-fractional part) */
		} channels[DP_MAX_CHANNELS];
		/** @ref AURORA_DATA_SM_AUDIT records only. */
		struct aurora_bin_sm_audit sm_audit;
	};
} __packed;

BUILD_ASSERT(sizeof(struct aurora_bin_frame_header) == 32,
	     "frame header size changed — bump AURORA_BIN_VERSION");
BUILD_ASSERT(sizeof(struct aurora_bin_record) == 32,
	     "record size changed — bump AURORA_BIN_VERSION");
BUILD_ASSERT(sizeof(struct aurora_bin_sm_audit) ==
	     DP_MAX_CHANNELS * 2 * sizeof(int32_t),
	     "audit payload must fill exactly the channel area");

/**
 * @brief Convert the live flight log on raw flash to a text formatter output.
 *
 * Walks frames in the configured @c auxspace,flight-log partition starting
 * at offset 0; for each valid frame reconstructs the original
 * @ref datapoint stream and feeds it through @p out_fmt at @p out_path.
 * Reading stops at the first frame whose magic is invalid (== unwritten
 * flash) or whose @c flight_id differs from the first frame's — that's
 * how the boundary between the current flight and any leftover data from
 * a previous flight is detected.
 *
 * The flash partition is left intact.  The caller is responsible for not
 * running conversion concurrently with active logging.
 *
 * @param out_fmt   Target formatter (e.g. @c data_logger_csv_formatter).
 * @param out_path  Destination path for the converted output.
 * @retval 0 on success, negative errno on failure.
 */
#if defined(CONFIG_DATA_LOGGER_CONVERT)
int data_logger_convert(const struct data_logger_formatter *out_fmt,
			const char *out_path);
#endif /* CONFIG_DATA_LOGGER_CONVERT */

/** @} */

/** @} */

extern struct data_logger sm_logger;
extern atomic_t sm_logger_live;

#if defined(CONFIG_DATA_LOGGER_CONVERT)
extern struct k_sem convert_idle;
extern struct k_sem convert_request;

/**
 * @brief Ask the converter thread to translate the just-closed binary log.
 *
 * Close the binary logger first.
 */
void data_logger_convert_request(void);

/**
 * @brief Is a post-flight conversion requested or running?
 *
 * @retval true  conversion is pending or running.
 * @retval false the flight recorder is free.
 */
bool data_logger_convert_busy(void);
#else
/* No converter in the build: nothing ever owns the recorder after landing,
 * so the arming interlock that waits on it is always satisfied.
 */
static inline void data_logger_convert_request(void) {}
static inline bool data_logger_convert_busy(void) { return false; }
#endif /* CONFIG_DATA_LOGGER_CONVERT */

/* Decouple logging from the SM hot path: SM pushes datapoints into this
 * queue with K_NO_WAIT; a dedicated logger thread drains it and owns all
 * FS-touching operations (write + periodic flush). Sized to absorb the
 * worst-case flush stall at full IMU+baro rate.
 */
#define LOG_MSGQ_DEPTH 256
#define LOG_FLUSH_PERIOD_MS 1000

/* How long SM→ARMED will wait for a pending conversion to finish. */
#define LOG_ARM_CONVERT_TIMEOUT_MS 1500

#if defined(CONFIG_DATA_LOGGER_CONVERT)
void pick_convert_out_base(char *out, size_t out_sz);
void converter_task(void *, void *, void *);
#endif /* CONFIG_DATA_LOGGER_CONVERT */

/**
 * @brief Queue a datapoint for the logger thread.
 *
 * Stamps it with the current state machine state (see
 * @ref data_logger_sm_audit) unless it already carries one.  Drops it if
 * the queue is full rather than block the caller.
 *
 * @ingroup lib_data_logger
 */
void log_enqueue(const struct datapoint *dp);
void logger_task(void *, void *, void *);
#endif /* AURORA_LIB_DATA_LOGGER_H_ */
