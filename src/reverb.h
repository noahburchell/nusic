#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum reverb_model {
	REVERB_FREEVERB,
	REVERB_PLATE,
	REVERB_HALL,
};

// the model takes two channels and gives back only the reverb of them, the dry signal stays with the caller
// false when there is no memory for it
bool reverb_init(enum reverb_model model);
void reverb_fini(void);
// never on the realtime thread, the delay lines follow the rate and blocks of up to frames get their room here
bool reverb_rate(uint32_t rate, uint32_t frames);
// both are realtime safe once reverb_rate returned true, n is at most the frames given to it
void reverb_mute(void);
void reverb_run(float* l, float* r, float* wet_l, float* wet_r, uint32_t n);

#ifdef __cplusplus
}
#endif
