/**
 * @file kalman.c
 * @brief Kalman filter for apogee detection.
 *
 * Implements a 2-state (altitude, vertical velocity) Kalman filter that
 * tracks barometric altitude and detects apogee via a velocity zero-crossing.
 *
 * Copyright (c) 2026, Auxspace e.V.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <math.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <aurora/lib/filter.h>

#if defined(CONFIG_DATA_LOGGER)
#include <aurora/lib/data_logger.h>
#define KF_LOG_DECIMATION 10  /* frequency, which is used to log filter updates */
#endif /* CONFIG_DATA_LOGGER */

LOG_MODULE_REGISTER(kalman, CONFIG_AURORA_FILTER_LOG_LEVEL);

/* Normalized-innovation-squared (Mahalanobis) gate for baro updates.
 * y*y/S above this is treated as a sensor glitch and the update is
 * skipped.  25 ~= 5-sigma; self-scaling via S, so no Kconfig knob.
 */
#define FILTER_NIS_GATE 25.0

/* Updates to ignore before the NIS gate arms.  Protects the initial
 * transient where the prior may be grossly wrong but P shrinks below
 * R quickly.  At 10 Hz this is ~3 s of pad time.
 */
#define FILTER_NIS_WARMUP 30

/* Inertial sanity band on world-frame vertical accel at the apogee
 * decision point.  Coast/drag is small; boost is tens of g.  Rejects
 * obviously non-apogee kinematics without a tuning parameter.
 */
#define FILTER_APOGEE_ACCEL_BAND 20.0

/* filter_init – see filter.h */
int filter_init(struct filter *filter)
{
	if (filter == NULL)
		return -EINVAL;

	const double q_alt =
		((double)CONFIG_FILTER_Q_ALT_MILLISCALE) / FILTER_SCALE_DIVISOR;

	const double q_vel =
		((double)CONFIG_FILTER_Q_VEL_MILLISCALE) / FILTER_SCALE_DIVISOR;

	const double r_meas =
		((double)CONFIG_FILTER_R_MILLISCALE) / FILTER_SCALE_DIVISOR;

	filter->state[0] = 0.0;
	filter->state[1] = 0.0;

	filter->covariance[0][0] = 10.0;
	filter->covariance[0][1] = 0.0;
	filter->covariance[1][0] = 0.0;
	filter->covariance[1][1] = 10.0;

	filter->noise_p[0][0] = q_alt;
	filter->noise_p[0][1] = 0.0;
	filter->noise_p[1][0] = 0.0;
	filter->noise_p[1][1] = q_vel;

	filter->noise_m = r_meas;

	filter->peak_altitude = 0.0;
	filter->last_accel_vert = 0.0;
	filter->consecutive_apogee = 0;
	filter->apogee_latched = 0;
	filter->updates_since_init = 0;

	return 0;
}

/* filter_predict – see filter.h */
int filter_predict(struct filter *filter, int64_t dt, double a_vert)
{
	if (filter == NULL || dt <= 0)
		return -EINVAL;

	if (!isfinite(a_vert))
		return -EDOM;

	const double dt_s = (double)dt / 1e9;

	/* Clamp dt to prevent filter explosion */
	if (dt_s > 1.0)
		return -EINVAL;

	/* State prediction with a_vert as control input
	 * (F unchanged; B = [0.5*dt^2, dt]^T applied to a_vert) */
	const double altitude = filter->state[0];
	const double velocity = filter->state[1];

	filter->state[0] = altitude + velocity * dt_s + 0.5 * a_vert * dt_s * dt_s;
	filter->state[1] = velocity + a_vert * dt_s;
	filter->last_accel_vert = a_vert;

	/* Scale process noise with dt */
	const double Q00 = filter->noise_p[0][0] * dt_s;
	const double Q11 = filter->noise_p[1][1] * dt_s;

	/* Covariance prediction */
	const double P00 = filter->covariance[0][0];
	const double P01 = filter->covariance[0][1];
	const double P10 = filter->covariance[1][0];
	const double P11 = filter->covariance[1][1];

	filter->covariance[0][0] = P00 + dt_s*(P10 + P01) + dt_s*dt_s*P11 + Q00;
	filter->covariance[0][1] = P01 + dt_s*P11;
	filter->covariance[1][0] = P10 + dt_s*P11;
	filter->covariance[1][1] = P11 + Q11;

	return 0;
}

#if defined(CONFIG_DATA_LOGGER)
static void log_filter(struct filter *filter, double y, double S, bool accepted)
{
	struct datapoint dp_diag = {
		.timestamp_ns = k_ticks_to_ns_floor64(k_uptime_ticks()),
		.type = AURORA_DATA_KF_DIAG,
		.channel_count = 2
	};
	sensor_value_from_double(&dp_diag.channels[0], filter->covariance[0][0]);
	sensor_value_from_double(&dp_diag.channels[1], filter->covariance[1][1]);
	log_enqueue(&dp_diag);

	struct datapoint dp_inno = {
		.timestamp_ns = k_ticks_to_ns_floor64(k_uptime_ticks()),
		.type = AURORA_DATA_KF_INNO,
		.channel_count = 3
	};
	sensor_value_from_double(&dp_inno.channels[0], y);
	sensor_value_from_double(&dp_inno.channels[1], S);
	dp_inno.channels[2].val1 = accepted;
	dp_inno.channels[2].val2 = 0;
	log_enqueue(&dp_inno);

}
#endif /* CONFIG_DATA_LOGGER*/

/* filter_update – see filter.h */
int filter_update(struct filter *filter, double z)
{
	if (filter == NULL)
		return -EINVAL;

	if (!isfinite(z))
		return -EDOM;

	/* Innovation */
	double y = z - filter->state[0];

	/* Innovation covariance */
	double S = filter->covariance[0][0] + filter->noise_m;

	if (fabs(S) < 1e-12)
		return -EDOM;

	filter->updates_since_init++;

	/* Innovation gate: reject measurements that are statistically
	 * inconsistent with the current estimate.  The gate only arms
	 * after a short warm-up and once the filter is more certain
	 * than the sensor (P[0][0] <= R), so the initial convergence
	 * transient still accepts large but legitimate innovations.
	 */
	if (filter->updates_since_init > FILTER_NIS_WARMUP &&
	    filter->covariance[0][0] <= filter->noise_m &&
	    (y * y) > FILTER_NIS_GATE * S) {
#if defined(CONFIG_DATA_LOGGER)
		log_filter(filter, y, S, 0);
#endif /* CONFIG_DATA_LOGGER */
		return 1;
	}

#if defined(CONFIG_DATA_LOGGER)
	if ((filter->updates_since_init % KF_LOG_DECIMATION) == 0)
		log_filter(filter, y, S, 1);
#endif /* CONFIG_DATA_LOGGER */

	/* Kalman gain */
	const double K0 = filter->covariance[0][0] / S;
	const double K1 = filter->covariance[1][0] / S;

	/* State update */
	filter->state[0] += K0 * y;
	filter->state[1] += K1 * y;

	/* Covariance update */
	const double P00 = filter->covariance[0][0];
	const double P01 = filter->covariance[0][1];
	const double P10 = filter->covariance[1][0];
	const double P11 = filter->covariance[1][1];

	filter->covariance[0][0] = P00 - K0 * P00;
	filter->covariance[0][1] = P01 - K0 * P01;
	filter->covariance[1][0] = P10 - K1 * P00;
	filter->covariance[1][1] = P11 - K1 * P01;

	return 0;
}

/* filter_detect_apogee – see filter.h */
int filter_detect_apogee(struct filter *filter)
{
	if (filter == NULL)
		return -EINVAL;

	const double altitude = filter->state[0];
	const double velocity = filter->state[1];

	/* Always track peak, even after latching, so a re-init starts fresh. */
	if (altitude > filter->peak_altitude)
		filter->peak_altitude = altitude;

	if (filter->apogee_latched)
		return 0;

	/* Velocity is the leading indicator at apogee, so fire as soon as
	 * the filter's velocity estimate goes non-positive and altitude
	 * has dropped below the tracked peak.  Debounce + the inertial
	 * sanity band handle noise rejection without adding a hysteresis
	 * band that would delay detection during coast.
	 */
	const int velocity_ok = velocity <= 0.0;
	const int descent_ok = altitude < filter->peak_altitude;
	const int inertial_ok =
		fabs(filter->last_accel_vert) < FILTER_APOGEE_ACCEL_BAND;

	if (velocity_ok && descent_ok && inertial_ok) {
		filter->consecutive_apogee++;
	} else {
		filter->consecutive_apogee = 0;
	}

	if (filter->consecutive_apogee >= CONFIG_FILTER_APOGEE_DEBOUNCE_SAMPLES) {
		filter->apogee_latched = 1;
		return 1;
	}

	return 0;
}
