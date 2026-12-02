#pragma once

#include <stdint.h>

// the effects of the effects page but the clip, on floats with full scale at 1 and ch channels to a frame
// fx_rate is never on the realtime thread, the others are realtime safe
void fx_rate(uint32_t rate);
// the bass starts from silence
void fx_mute(void);
// a low shelf that raises every channel below 100 Hz by db
void fx_bass(float* x, uint32_t frames, uint32_t ch, float db);
// the stereo width of channels l and r, 0 is mono, 1 leaves them as they are
void fx_width(float* x, uint32_t frames, uint32_t ch, uint32_t l, uint32_t r, float w);
// rounds n samples to bits of depth, 1 to 23
void fx_crush(float* x, uint32_t n, uint32_t bits);
