#pragma once

#include <spa/param/audio/raw.h>
#include <stdint.h>

// the soft clip is straight up to at, from there a parabola bends it into full scale where the straight line would be at end
// all three are for a full scale of 1, with at and end at 1 and bend at 0 the same curve is a hard clip
struct clip {
	double at;
	double end;
	double bend;
	bool   soft;
};

// writes the n samples of src times g to dst, clipped at full scale by c, then times v
typedef void gain_fn(void* restrict dst, const void* restrict src, uint32_t n, float g, float v, const struct clip* c);
// the samples times g, into floats with full scale at 1, not clipped
typedef void load_fn(float* restrict dst, const void* restrict src, uint32_t n, float g);
// floats with full scale at 1, times v and clipped at full scale, into samples of the format
typedef void store_fn(void* restrict dst, const float* restrict src, uint32_t n, float v);

struct gain_ops {
	gain_fn*  scale;
	load_fn*  load;
	store_fn* store;
};

// the functions for packed samples of the format, false when there are none
bool gain_for(enum spa_audio_format format, struct gain_ops* ops);
// the clip that leaves the straight line at knee of full scale, 1 or more is a hard clip
void clip_knee(struct clip* c, float knee);
// floats with full scale at 1, in place
void clip_floats(float* x, uint32_t n, const struct clip* c);
