// SPDX-License-Identifier: GPL-3.0-or-later
// WaveX DM-32: 400-406 MHz narrowband multi-protocol radiosonde core dispatcher.
#include "sonde_int.h"
#include "../board.h"
#include "../rf.h"
#include "../radio.h"
#include "../fmath.h"
#include "../mini.h"

#define SONDE_FMIN  16000000u
#define SONDE_FMAX  rf_rx_max()
#define SONDE_FDEF  403000000u

const sonde_profile_t sonde_profiles[SONDE_COUNT] = {
	[SONDE_RS41]   = { "Vaisala RS41",     "RS41",   "GFSK", 4800, 0, 403000000u },
	[SONDE_RS92]   = { "Vaisala RS92",     "RS92",   "GFSK", 2400, 0, 403000000u },
	[SONDE_DFM]    = { "Graw DFM17/09/06", "DFM",    "GFSK", 2500, 0, 402000000u },
	[SONDE_M10]    = { "Meteomodem M10",   "M10",    "GFSK", 9600, 1, 402000000u },
	[SONDE_M20]    = { "Meteomodem M20",   "M20",    "GFSK", 9600, 1, 402500000u },
	[SONDE_IMET4]  = { "InterMet iMet-4",  "iMet4",  "AFSK", 1200, 0, 403000000u },
	[SONDE_IMET54] = { "InterMet iMet-54", "iMet54", "GFSK", 4800, 0, 403000000u },
	[SONDE_LMS6]   = { "LM LMS6-403",      "LMS6",   "GFSK", 4800, 0, 403000000u },
	[SONDE_MRZ]    = { "Meteo-Radiy MRZ",  "MRZ",    "FSK",  2400, 0, 403000000u },
	[SONDE_WXR301] = { "Weathex WxR-301",  "WxR301", "FSK",  4800, 0, 403000000u },
	[SONDE_MTS01]  = { "Meteosis MTS01",   "MTS01",  "GFSK", 1200, 0, 403000000u },
	[SONDE_CF06]   = { "Changfeng CF-06",  "CF-06",  "GFSK", 2400, 0, 403000000u },
	[SONDE_SRSC50] = { "Meteolabor C50",   "C50",    "FSK",  2400, 0, 403000000u },
};

sonde_state_t sonde_st;

// 3x windowed-sinc interpolator (Q14, identical to src/ssdv.c)
static const int16_t sph[3][8] = {
	{    0,   0,     0, 16384,     0,     0,   0,    0 },
	{ -213, 911, -2705, 13365,  6414, -1891, 604, -101 },
	{ -101, 604, -1891,  6414, 13365, -2705, 911, -213 },
};

static uint32_t rssi_ms;

uint16_t sonde_crc16_ccitt(const uint8_t *msg, unsigned nbytes, uint16_t init)
{
	uint16_t crc = init;
	for (unsigned i = 0; i < nbytes; i++) {
		crc ^= (uint16_t)msg[i] << 8;
		for (int b = 0; b < 8; b++) {
			crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
		}
	}
	return crc;
}

uint32_t sonde_isqrt_u32(uint32_t v)
{
	uint32_t r = 0, b = 1u << 30;
	while (b > v) b >>= 2;
	while (b) {
		if (v >= r + b) { v -= r + b; r = (r >> 1) + b; }
		else r >>= 1;
		b >>= 2;
	}
	return r;
}

void sonde_ecef_to_wgs84(double x_m, double y_m, double z_m, int32_t *lat_e5, int32_t *lon_e5, int32_t *alt_m)
{
	const double a = 6378137.0;
	const double b = 6356752.31424518;
	const double e2 = 6.69437999014132e-3;
	const double ep2 = 6.73949674227643e-3;
	double p = m_sqrt(x_m * x_m + y_m * y_m);
	if (p < 1.0) { *lat_e5 = 0; *lon_e5 = 0; *alt_m = 0; return; }
	double theta = m_atan2(z_m * a, p * b);
	double st = m_sin(theta), ct = m_cos(theta);
	double lat = m_atan2(z_m + ep2 * b * st * st * st, p - e2 * a * ct * ct * ct);
	double lon = m_atan2(y_m, x_m);
	double sl = m_sin(lat), cl = m_cos(lat);
	double N = a / m_sqrt(1.0 - e2 * sl * sl);
	double alt = (sl > 0.7 || sl < -0.7) ? (z_m / sl - N * (1.0 - e2)) : (p / cl - N);
	*lat_e5 = (int32_t)(lat * (180.0 / M_PI_D) * 100000.0);
	*lon_e5 = (int32_t)(lon * (180.0 / M_PI_D) * 100000.0);
	*alt_m = (int32_t)alt;
}

void sonde_init_data(sonde_data_t *out, sonde_type_t type, const char *subtype, int16_t rssi_dbm)
{
	memset(out, 0, sizeof(*out));
	out->type = type;
	if (subtype) strncpy(out->subtype, subtype, sizeof(out->subtype) - 1);
	out->temp_c_x10 = SONDE_TEMP_NA;
	out->humidity = SONDE_HUM_NA;
	out->rssi_dbm = rssi_dbm;
}

static void demod_reset(void)
{
	if (dvmem_owner == DV_SONDE) {
		sonde_ws_t *ws = sonde_ws();
		memset(ws, 0, sizeof(*ws));
		ws->pol = 1;
		ws->u.imet4.last_temp_x10 = SONDE_TEMP_NA;
		ws->u.imet4.last_hum = SONDE_HUM_NA;
	}
}

static uint32_t clamp_freq(uint32_t hz)
{
	uint32_t fmax = SONDE_FMAX;
	if (hz < SONDE_FMIN) return SONDE_FMIN;
	if (hz > fmax) return fmax;
	return hz;
}

void sonde_enter(sonde_type_t type, uint32_t hz)
{
	if (type >= SONDE_COUNT) type = SONDE_RS41;
	rssi_ms = 0;
	dvmem_owner = DV_SONDE;
	sonde_st.active = 1;
	sonde_st.type = type;
	if (!hz && !sonde_st.freq_hz) sonde_st.freq_hz = SONDE_FDEF;
	sonde_st.freq_hz = hz ? clamp_freq(hz) : clamp_freq(sonde_st.freq_hz);
	if (!sonde_st.step_hz) sonde_st.step_hz = 10000u;
	demod_reset();
	radio_sonde(1, sonde_st.freq_hz, sonde_profiles[sonde_st.type].wide_25k);
}

void sonde_leave(void)
{
	rssi_ms = 0;
	if (!sonde_st.active) return;
	sonde_st.active = 0;
	radio_sonde(0, 0, 0);
	if (dvmem_owner == DV_SONDE) dvmem_owner = DV_NONE;
}

void sonde_set_type(sonde_type_t type)
{
	if (type >= SONDE_COUNT) type = SONDE_RS41;
	if (sonde_st.type != type) {
		sonde_st.syncs = 0;
		sonde_st.frames_ok = 0;
		sonde_st.frames_bad = 0;
		sonde_st.max_alt_m = 0;
		sonde_st.burst = 0;
		memset(&sonde_st.cur, 0, sizeof(sonde_st.cur));
	}
	sonde_st.type = type;
	if (!sonde_st.active) return;
	demod_reset();
	radio_sonde(1, sonde_st.freq_hz, sonde_profiles[type].wide_25k);
}

void sonde_set_freq(uint32_t hz)
{
	sonde_st.freq_hz = clamp_freq(hz);
	if (!sonde_st.active) return;
	demod_reset();
	radio_sonde(1, sonde_st.freq_hz, sonde_profiles[sonde_st.type].wide_25k);
}

void sonde_step_freq(int dir)
{
	uint32_t f = sonde_st.freq_hz;
	uint32_t fmax = SONDE_FMAX;
	uint32_t step = sonde_st.step_hz ? sonde_st.step_hz : 10000u;
	if (dir > 0) f = (f + step <= fmax) ? f + step : SONDE_FMIN;
	else if (dir < 0) f = (f >= SONDE_FMIN + step) ? f - step : fmax;
	sonde_set_freq(f);
}

void sonde_rx_samples(const int16_t *pcm, int n)
{
	if (!pcm || n <= 0 || !sonde_st.active || dvmem_owner != DV_SONDE) return;
	sonde_ws_t *ws = sonde_ws();

	if (sonde_st.type == SONDE_IMET4) {
		sonde_imet4_push_8k(ws, pcm, n);
		return;
	}

	for (int i = 0; i < n; i++) {
		for (int k = 0; k < 7; k++) ws->hist[k] = ws->hist[k + 1];
		ws->hist[7] = pcm[i];
		for (int p = 0; p < 3; p++) {
			int32_t acc = 0;
			for (int k = 0; k < 8; k++) acc += (int32_t)ws->hist[k] * sph[p][k];
			ws->ring[ws->wr & (SONDE_RING_N - 1u)] = (int16_t)(acc >> 14);
			ws->wr++;
			switch (sonde_st.type) {
			case SONDE_RS41:   sonde_rs41_push(ws); break;
			case SONDE_RS92:   sonde_rs92_push(ws); break;
			case SONDE_DFM:    sonde_dfm_push(ws); break;
			case SONDE_M10:
			case SONDE_M20:    sonde_modem_push(ws); break;
			case SONDE_IMET54: sonde_imet54_push(ws); break;
			case SONDE_LMS6:   sonde_lms6_push(ws); break;
			case SONDE_MRZ:    sonde_mrz_push(ws); break;
			case SONDE_WXR301: sonde_wxr301_push(ws); break;
			case SONDE_MTS01:  sonde_mts01_push(ws); break;
			case SONDE_CF06:   sonde_cf06_push(ws); break;
			case SONDE_SRSC50: sonde_srsc50_push(ws); break;
			default: break;
			}
		}
	}
}

static void sonde_hist_push(const sonde_data_t *res)
{
	int same = 0;
	if (sonde_st.hist_n > 0 && sonde_st.hist[0].type == res->type) {
		int id_match = res->id[0]
		               ? (strcmp(sonde_st.hist[0].id, res->id) == 0)
		               : (!sonde_st.hist[0].id[0] && sonde_st.hist[0].freq_hz == res->freq_hz);
		if (id_match && (res->ts_ms - sonde_st.hist[0].ts_ms) <= 5000u) same = 1;
	}
	if (same) {
		uint16_t cnt = sonde_st.hist[0].rx_count;
		sonde_st.hist[0] = *res;
		sonde_st.hist[0].rx_count = (cnt < 999u) ? (uint16_t)(cnt + 1u) : 999u;
		sonde_st.hist[0].ts_valid = 0;
	} else {
		for (int i = SONDE_HIST_N - 1; i > 0; i--) sonde_st.hist[i] = sonde_st.hist[i - 1];
		sonde_st.hist[0] = *res;
		sonde_st.hist[0].rx_count = 1;
		sonde_st.hist[0].ts_valid = 0;
		if (sonde_st.hist_n < SONDE_HIST_N) sonde_st.hist_n++;
	}
	sonde_st.hist_seq++;
}

void sonde_clear_history(void)
{
	sonde_st.hist_n = 0;
	memset(sonde_st.hist, 0, sizeof(sonde_st.hist));
	sonde_st.syncs = 0;
	sonde_st.frames_ok = 0;
	sonde_st.frames_bad = 0;
	sonde_st.max_alt_m = 0;
	sonde_st.burst = 0;
	memset(&sonde_st.cur, 0, sizeof(sonde_st.cur));
	sonde_st.hist_seq++;
	sonde_st.seq++;
}

void sonde_tick(uint32_t ms)
{
	if (!sonde_st.active || dvmem_owner != DV_SONDE) return;
	sonde_ws_t *ws = sonde_ws();
	if (ws->ready_type) {
		uint8_t rt = ws->ready_type;
		sonde_type_t t = (sonde_type_t)(rt - 1u);
		sonde_data_t res;
		int ok = 0;
		switch (t) {
		case SONDE_RS41:   if (ws->ready_len >= 320u) ok = sonde_decode_rs41_frame(ws->ready_frame, sonde_st.rssi_dbm, &res); break;
		case SONDE_RS92:   if (ws->ready_len >= 240u) ok = sonde_decode_rs92_frame(ws->ready_frame, sonde_st.rssi_dbm, &res); break;
		case SONDE_DFM:    if (ws->ready_len >= 33u)  ok = sonde_dfm_decode_ws(ws, sonde_st.rssi_dbm, &res); break;
		case SONDE_M10:    if (ws->ready_len >= 101u) ok = sonde_decode_m10_frame(ws->ready_frame, sonde_st.rssi_dbm, &res); break;
		case SONDE_M20:    if (ws->ready_len >= 70u)  ok = sonde_decode_m20_frame(ws->ready_frame, sonde_st.rssi_dbm, &res); break;
		case SONDE_IMET4:  if (ws->ready_len >= 6u && ws->ready_len <= SONDE_MAX_FRM) ok = sonde_imet4_decode_ws(ws, sonde_st.rssi_dbm, &res); break;
		case SONDE_IMET54: if (ws->ready_len >= 64u)  ok = sonde_decode_imet54_frame(ws->ready_frame, sonde_st.rssi_dbm, &res); break;
		case SONDE_LMS6:   if (ws->ready_len >= 255u) ok = sonde_decode_lms6_frame(ws->ready_frame, sonde_st.rssi_dbm, &res); break;
		case SONDE_MRZ:    if (ws->ready_len >= 47u)  ok = sonde_decode_mrz_frame(ws->ready_frame, sonde_st.rssi_dbm, &res); break;
		case SONDE_WXR301: if (ws->ready_len >= 48u)  ok = sonde_decode_wxr301_frame(ws->ready_frame, sonde_st.rssi_dbm, &res); break;
		case SONDE_MTS01:  if (ws->ready_len >= 42u)  ok = sonde_decode_mts01_frame(ws->ready_frame, sonde_st.rssi_dbm, &res); break;
		case SONDE_CF06:   if (ws->ready_len >= 48u)  ok = sonde_decode_cf06_frame(ws->ready_frame, sonde_st.rssi_dbm, &res); break;
		case SONDE_SRSC50: if (ws->ready_len >= 44u)  ok = sonde_decode_srsc50_frame(ws->ready_frame, sonde_st.rssi_dbm, &res); break;
		default: break;
		}
		WX_SYNC();
		ws->ready_type = 0;
		if (ok) {
			if (sonde_st.frames_ok > 0 && sonde_st.cur.type == res.type) {
				if (!res.id[0] && sonde_st.cur.id[0]) {
					memcpy(res.id, sonde_st.cur.id, sizeof(res.id));
					if (!res.subtype[0]) memcpy(res.subtype, sonde_st.cur.subtype, sizeof(res.subtype));
				}
				if (!res.fix_ok && sonde_st.cur.fix_ok) {
					res.lat_e5 = sonde_st.cur.lat_e5;
					res.lon_e5 = sonde_st.cur.lon_e5;
					res.alt_m = sonde_st.cur.alt_m;
					res.climb_cm_s = sonde_st.cur.climb_cm_s;
					res.speed_cm_s = sonde_st.cur.speed_cm_s;
					res.sats = sonde_st.cur.sats;
					res.fix_ok = sonde_st.cur.fix_ok;
				}
			}
			if (res.fix_ok) {
				if (res.alt_m > sonde_st.max_alt_m) sonde_st.max_alt_m = res.alt_m;
				if (sonde_st.max_alt_m >= 2000 && res.alt_m < sonde_st.max_alt_m - 100 && res.climb_cm_s < -150) {
					sonde_st.burst = 1;
				}
			}
			res.ts_ms = millis();
			res.freq_hz = sonde_st.freq_hz;
			res.ts_valid = 0;
			sonde_st.cur = res;
			sonde_hist_push(&res);
			sonde_st.frames_ok++;
			sonde_st.seq++;
		} else {
			sonde_st.frames_bad++;
		}
	}

	rssi_ms += ms;
	if (rssi_ms >= 100u) {
		rssi_ms = 0;
		sonde_st.rssi_dbm = (int16_t)rf_nb_rssi_dbm();
	}
}
