#include "gain.h"

#include <math.h>

// the loops round half away from zero without a call into libm
// gcc vectorises them only with -fno-trapping-math, which configure sets

// the soft clip is straight up to the knee, from there a parabola bends it into full scale
// the parabola ends flat where the straight line would be at 2 - knee, all three are for a full scale of 1
static bool soft;
static double soft_at;
static double soft_end;
static double soft_bend;

void gain_soft(bool on, double knee) {
	soft = on && knee < 1.0;
	if(!soft) {
		return;
	}

	soft_at = knee;
	soft_end = 2.0 - knee;
	soft_bend = 1.0 / (4.0 * (1.0 - knee));
}

static void soft_s16(void* restrict dst, const void* restrict src, uint32_t n, float g, float vol) {
	const int16_t* s = src;
	int16_t* d = dst;
	float at = (float)(soft_at * 32767.0);
	float end = (float)(soft_end * 32767.0);
	float bend = (float)(soft_bend / 32767.0);
	uint32_t i;

	for(i = 0; i < n; i++) {
		float v = (float)s[i] * g;
		float a = fabsf(v);
		float e;

		a = a > end ? end : a;
		e = a - at;
		e = e < 0.0f ? 0.0f : e;
		a -= e * e * bend;
		d[i] = (int16_t)copysignf(a * vol + 0.5f, v);
	}
}

static void soft_s32(void* restrict dst, const void* restrict src, uint32_t n, float g, float vol) {
	const int32_t* s = src;
	int32_t* d = dst;
	double at = soft_at * 2147483647.0;
	double end = soft_end * 2147483647.0;
	double bend = soft_bend / 2147483647.0;
	double k = (double)g;
	double m = (double)vol;
	uint32_t i;

	for(i = 0; i < n; i++) {
		double v = (double)s[i] * k;
		double a = fabs(v);
		double e;

		a = a > end ? end : a;
		e = a - at;
		e = e < 0.0 ? 0.0 : e;
		a -= e * e * bend;
		d[i] = (int32_t)copysign(a * m + 0.5, v);
	}
}

static void soft_f32(void* restrict dst, const void* restrict src, uint32_t n, float g, float vol) {
	const float* s = src;
	float* d = dst;
	float at = (float)soft_at;
	float end = (float)soft_end;
	float bend = (float)soft_bend;
	uint32_t i;

	for(i = 0; i < n; i++) {
		float v = s[i] * g;
		float a = fabsf(v);
		float e;

		a = a > end ? end : a;
		e = a - at;
		e = e < 0.0f ? 0.0f : e;
		a -= e * e * bend;
		d[i] = copysignf(a * vol, v);
	}
}

static void soft_f64(void* restrict dst, const void* restrict src, uint32_t n, float g, float vol) {
	const double* s = src;
	double* d = dst;
	double at = soft_at;
	double end = soft_end;
	double bend = soft_bend;
	double k = (double)g;
	double m = (double)vol;
	uint32_t i;

	for(i = 0; i < n; i++) {
		double v = s[i] * k;
		double a = fabs(v);
		double e;

		a = a > end ? end : a;
		e = a - at;
		e = e < 0.0 ? 0.0 : e;
		a -= e * e * bend;
		d[i] = copysign(a * m, v);
	}
}

// a gain of 1 or less cannot push a sample of the file past full scale, so the soft clip starts above it
// without the soft clip a sample past full scale is cut off at it, the volume then scales the clipped sample
static void scale_s16(void* restrict dst, const void* restrict src, uint32_t n, float g, float vol) {
	const int16_t* s = src;
	int16_t* d = dst;
	float k = g * vol;
	float hi = 32767.0f * vol;
	float lo = -32768.0f * vol;
	uint32_t i;

	if(soft && g > 1.0f) {
		soft_s16(dst, src, n, g, vol);
		return;
	}

	for(i = 0; i < n; i++) {
		float v = (float)s[i] * k;

		v = v > hi ? hi : v;
		v = v < lo ? lo : v;
		d[i] = (int16_t)(v + (v < 0.0f ? -0.5f : 0.5f));
	}
}

// a float holds 24 bits, so 32 bit samples go through a double
static void scale_s32(void* restrict dst, const void* restrict src, uint32_t n, float g, float vol) {
	const int32_t* s = src;
	int32_t* d = dst;
	double k = (double)g * (double)vol;
	double hi = 2147483647.0 * (double)vol;
	double lo = -2147483648.0 * (double)vol;
	uint32_t i;

	if(soft && g > 1.0f) {
		soft_s32(dst, src, n, g, vol);
		return;
	}

	for(i = 0; i < n; i++) {
		double v = (double)s[i] * k;

		v = v > hi ? hi : v;
		v = v < lo ? lo : v;
		d[i] = (int32_t)(v + (v < 0.0 ? -0.5 : 0.5));
	}
}

static void scale_f32(void* restrict dst, const void* restrict src, uint32_t n, float g, float vol) {
	const float* s = src;
	float* d = dst;
	float k = g * vol;
	uint32_t i;

	if(soft && g > 1.0f) {
		soft_f32(dst, src, n, g, vol);
		return;
	}

	for(i = 0; i < n; i++) {
		float v = s[i] * k;

		v = v > vol ? vol : v;
		d[i] = v < -vol ? -vol : v;
	}
}

static void scale_f64(void* restrict dst, const void* restrict src, uint32_t n, float g, float vol) {
	const double* s = src;
	double* d = dst;
	double k = (double)g * (double)vol;
	double m = (double)vol;
	uint32_t i;

	if(soft && g > 1.0f) {
		soft_f64(dst, src, n, g, vol);
		return;
	}

	for(i = 0; i < n; i++) {
		double v = s[i] * k;

		v = v > m ? m : v;
		d[i] = v < -m ? -m : v;
	}
}

// the clip of the reverb path, in place on floats with full scale at 1
static void clip(float* x, uint32_t n, float g) {
	float at = (float)soft_at;
	float end = (float)soft_end;
	float bend = (float)soft_bend;
	uint32_t i;

	if(!soft || g <= 1.0f) {
		for(i = 0; i < n; i++) {
			float v = x[i] > 1.0f ? 1.0f : x[i];

			x[i] = v < -1.0f ? -1.0f : v;
		}

		return;
	}

	for(i = 0; i < n; i++) {
		float a = fabsf(x[i]);
		float e;

		a = a > end ? end : a;
		e = a - at;
		e = e < 0.0f ? 0.0f : e;
		a -= e * e * bend;
		x[i] = copysignf(a, x[i]);
	}
}

static void load_s16(float* restrict d, const void* restrict src, uint32_t n, float g) {
	const int16_t* s = src;
	float k = g / 32768.0f;
	uint32_t i;

	for(i = 0; i < n; i++) {
		d[i] = (float)s[i] * k;
	}

	clip(d, n, g);
}

static void load_s32(float* restrict d, const void* restrict src, uint32_t n, float g) {
	const int32_t* s = src;
	float k = g / 2147483648.0f;
	uint32_t i;

	for(i = 0; i < n; i++) {
		d[i] = (float)s[i] * k;
	}

	clip(d, n, g);
}

static void load_f32(float* restrict d, const void* restrict src, uint32_t n, float g) {
	const float* s = src;
	uint32_t i;

	for(i = 0; i < n; i++) {
		d[i] = s[i] * g;
	}

	clip(d, n, g);
}

static void load_f64(float* restrict d, const void* restrict src, uint32_t n, float g) {
	const double* s = src;
	double k = (double)g;
	uint32_t i;

	for(i = 0; i < n; i++) {
		d[i] = (float)(s[i] * k);
	}

	clip(d, n, g);
}

static void store_s16(void* restrict dst, const float* restrict s, uint32_t n, float vol) {
	int16_t* d = dst;
	float k = vol * 32768.0f;
	uint32_t i;

	for(i = 0; i < n; i++) {
		float v = s[i] * k;

		v = v > 32767.0f ? 32767.0f : v;
		v = v < -32768.0f ? -32768.0f : v;
		d[i] = (int16_t)(v + (v < 0.0f ? -0.5f : 0.5f));
	}
}

static void store_s32(void* restrict dst, const float* restrict s, uint32_t n, float vol) {
	int32_t* d = dst;
	double k = (double)vol * 2147483648.0;
	uint32_t i;

	for(i = 0; i < n; i++) {
		double v = (double)s[i] * k;

		v = v > 2147483647.0 ? 2147483647.0 : v;
		v = v < -2147483648.0 ? -2147483648.0 : v;
		d[i] = (int32_t)(v + (v < 0.0 ? -0.5 : 0.5));
	}
}

static void store_f32(void* restrict dst, const float* restrict s, uint32_t n, float vol) {
	float* d = dst;
	uint32_t i;

	for(i = 0; i < n; i++) {
		float v = s[i] * vol;

		v = v > 1.0f ? 1.0f : v;
		d[i] = v < -1.0f ? -1.0f : v;
	}
}

static void store_f64(void* restrict dst, const float* restrict s, uint32_t n, float vol) {
	double* d = dst;
	double k = (double)vol;
	uint32_t i;

	for(i = 0; i < n; i++) {
		double v = (double)s[i] * k;

		v = v > 1.0 ? 1.0 : v;
		d[i] = v < -1.0 ? -1.0 : v;
	}
}

bool gain_for(enum spa_audio_format format, struct gain_ops* ops) {
	if(format == SPA_AUDIO_FORMAT_S16) {
		*ops = (struct gain_ops){ scale_s16, load_s16, store_s16 };
	} else if(format == SPA_AUDIO_FORMAT_S32) {
		*ops = (struct gain_ops){ scale_s32, load_s32, store_s32 };
	} else if(format == SPA_AUDIO_FORMAT_F32) {
		*ops = (struct gain_ops){ scale_f32, load_f32, store_f32 };
	} else if(format == SPA_AUDIO_FORMAT_F64) {
		*ops = (struct gain_ops){ scale_f64, load_f64, store_f64 };
	} else {
		return false;
	}

	return true;
}
