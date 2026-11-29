#include "reverb.h"

#include <freeverb/progenitor2.hpp>
#include <freeverb/revmodel.hpp>
#include <freeverb/strev.hpp>
#include <algorithm>
#include <memory>

// processreplace grows its buffers whenever a block is longer than every one before it,
// so reverb_rate runs one block of the longest length and the realtime thread never allocates
static fv3::revbase_f* model;
static uint32_t model_rate;

// the wet level of each model brings pink noise out about as loud as it went in
bool reverb_init(enum reverb_model m) {
	float wet = 1.33f;

	try {
		if(m == REVERB_PLATE) {
			model = new fv3::strev_f();
			wet = 0.61f;
		} else if(m == REVERB_HALL) {
			model = new fv3::progenitor2_f();
			wet = 1.95f;
		} else {
			// the room and the damping of the original freeverb, the library starts with a much smaller room
			fv3::revmodel_f* f = new fv3::revmodel_f();

			f->setroomsize(0.5f);
			f->setdamp(0.5f);
			model = f;
		}

		model->setdryr(0.0f);
		model->setwetr(wet);
		model->setwidth(1.0f);
	} catch(...) {
		delete model;
		model = nullptr;
		return false;
	}

	return true;
}

void reverb_fini(void) {
	delete model;
	model = nullptr;
	model_rate = 0;
}

bool reverb_rate(uint32_t rate, uint32_t frames) {
	if(!model) {
		return false;
	}

	try {
		std::unique_ptr<float[]> quiet(new float[static_cast<size_t>(frames) * 4]());
		float* l = quiet.get();

		if(rate != model_rate) {
			model_rate = 0;
			model->setSampleRate(static_cast<float>(rate));
			model_rate = rate;
		}

		model->processreplace(l, l + frames, l + 2 * frames, l + 3 * frames, frames);
		model->mute();
	} catch(...) {
		return false;
	}

	return true;
}

void reverb_mute(void) {
	model->mute();
}

void reverb_run(float* l, float* r, float* wet_l, float* wet_r, uint32_t n) {
	try {
		model->processreplace(l, r, wet_l, wet_r, n);
	} catch(...) {
		std::fill(wet_l, wet_l + n, 0.0f);
		std::fill(wet_r, wet_r + n, 0.0f);
	}
}
