#include "fx.h"

#include <math.h>
#include <spa/param/audio/raw.h>
#include <string.h>

// the low shelf of the audio eq cookbook with a slope of 1, at BASS_HZ it has risen half its dB
#define BASS_HZ 100.0
// a filter this quiet lets go of its state, so silence never decays into denormals
#define QUIET 1e-30
// adding and taking away 1.5 * 2^23 rounds a float under 2^22 to a whole number without a call into libm
#define ROUND 12582912.0f

struct history {
	double x1;
	double x2;
	double y1;
	double y2;
};

static struct {
	struct history state[SPA_AUDIO_MAX_CHANNELS];
	double         cos_w;
	double         alpha;
	double         db;
	double         b0;
	double         b1;
	double         b2;
	double         a1;
	double         a2;
	bool           ready;
} shelf;

void fx_rate(uint32_t rate) {
	double w = 2.0 * M_PI * BASS_HZ / (double)rate;

	shelf.cos_w = cos(w);
	shelf.alpha = sin(w) / M_SQRT2;
	shelf.ready = false;
}

void fx_mute(void) {
	memset(shelf.state, 0, sizeof(shelf.state));
}

// at 0 dB the coefficients come out exact, the filter then returns what goes in
static void design(double db) {
	double a = pow(10.0, db / 40.0);
	double k = 2.0 * sqrt(a) * shelf.alpha;
	double c = shelf.cos_w;
	double a0 = (a + 1.0) + (a - 1.0) * c + k;

	shelf.b0 = a * ((a + 1.0) - (a - 1.0) * c + k) / a0;
	shelf.b1 = 2.0 * a * ((a - 1.0) - (a + 1.0) * c) / a0;
	shelf.b2 = a * ((a + 1.0) - (a - 1.0) * c - k) / a0;
	shelf.a1 = -2.0 * ((a - 1.0) + (a + 1.0) * c) / a0;
	shelf.a2 = ((a + 1.0) + (a - 1.0) * c - k) / a0;
	shelf.db = db;
	shelf.ready = true;
}

static double settle(double v) {
	return fabs(v) < QUIET ? 0.0 : v;
}

void fx_bass(float* x, uint32_t frames, uint32_t ch, float db) {
	double b0;
	double b1;
	double b2;
	double a1;
	double a2;
	uint32_t c;
	uint32_t i;

	if(!shelf.ready || (double)db < shelf.db || (double)db > shelf.db) {
		design((double)db);
	}

	b0 = shelf.b0;
	b1 = shelf.b1;
	b2 = shelf.b2;
	a1 = shelf.a1;
	a2 = shelf.a2;
	for(c = 0; c < ch; c++) {
		struct history* h = &shelf.state[c];
		double x1 = h->x1;
		double x2 = h->x2;
		double y1 = h->y1;
		double y2 = h->y2;
		float* p = x + c;

		for(i = 0; i < frames; i++) {
			double in = (double)p[(size_t)i * ch];
			double out = b0 * in + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;

			x2 = x1;
			x1 = in;
			y2 = y1;
			y1 = out;
			p[(size_t)i * ch] = (float)out;
		}

		*h = (struct history){ settle(x1), settle(x2), settle(y1), settle(y2) };
	}
}

void fx_width(float* x, uint32_t frames, uint32_t ch, uint32_t l, uint32_t r, float w) {
	float same = 0.5f + 0.5f * w;
	float cross = 0.5f - 0.5f * w;
	uint32_t i;

	for(i = 0; i < frames; i++) {
		float* f = x + (size_t)i * ch;
		float a = f[l];
		float b = f[r];

		f[l] = same * a + cross * b;
		f[r] = same * b + cross * a;
	}
}

void fx_crush(float* x, uint32_t n, uint32_t bits) {
	float steps = (float)(1u << (bits - 1));
	float inv = 1.0f / steps;
	uint32_t i;

	for(i = 0; i < n; i++) {
		x[i] = (x[i] * steps + ROUND - ROUND) * inv;
	}
}
