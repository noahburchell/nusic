#pragma once

#include <spa/param/audio/raw.h>
#include <stdint.h>

// writes the n samples of src times g to dst, a sample past full scale is clipped to it, then times v
// with the soft clip on and g above 1, the samples near full scale are bent into it instead
typedef void gain_fn(void* restrict dst, const void* restrict src, uint32_t n, float g, float v);
// the same gain and clip, into floats with full scale at 1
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
// the soft clip leaves the straight line at knee of full scale, from 0 to 1, where 1 is a hard clip
// set before the first stream opens, the realtime thread reads it without a lock
void gain_soft(bool on, double knee);
