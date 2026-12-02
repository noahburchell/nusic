#include "output.h"

#include "fx.h"
#include "gain.h"
#include "report.h"
#include "reverb.h"
#include "ring.h"

#include <errno.h>
#include <math.h>
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <spa/utils/result.h>
#include <string.h>

// the ring holds about this much audio, the decoder refills it at half
// an eighth of it stays free: after a flush the stream has yet to skip what the ring holds,
// and the audio that follows has to be in the ring before the stream asks for it
#define RING_SECONDS 2
#define RING_MAX     (16u << 20)
#define RESERVE_DIV  8
#define URGENT_DIV   4
// the levels are kept in units of 1/2^24, a change of any of them is spread over blocks of RAMP frames
#define LEVEL_ONE (1u << 24)
#define RAMP      32
// the effects work through blocks of CHUNK frames, a multiple of RAMP
// at the end of the queue it rings on until a whole buffer of it stays under TAIL_FLOOR, at most TAIL_SECONDS
#define CHUNK        1024
#define TAIL_FLOOR   (1.0f / 65536.0f)
#define TAIL_SECONDS 5

typedef void wake_fn(void);

static struct {
	struct pw_thread_loop*    loop;
	struct pw_loop*           events;
	struct pw_context*        context;
	struct pw_core*           core;
	struct pw_stream*         stream;
	struct spa_source*        drain;
	wake_fn*                  wake;
	struct spa_hook           core_hook;
	struct spa_hook           stream_hook;
	struct spa_audio_info_raw format;
	struct ring               ring;
	struct gain_ops           ops;
	uint32_t                  stride;
	uint32_t                  reserve;
	uint32_t                  urgent;
	uint32_t                  left;
	uint32_t                  right;
	uint32_t                  tail;
	atomic_ullong             played;
	atomic_bool               draining;
	atomic_bool               drained;
	atomic_bool               failed;
	atomic_bool               interrupt;
	atomic_bool               drain_sent;
	atomic_uint               level[OUT_LEVELS];
	atomic_uint               crush;
	uint32_t                  now[OUT_LEVELS];
	bool                      reverb_ok;
	bool                      reverb_warned;
	bool                      ring_ready;
} out = { .level = { [OUT_GAIN] = LEVEL_ONE, [OUT_WIDTH] = LEVEL_ONE, [OUT_KNEE] = LEVEL_ONE, [OUT_VOLUME] = LEVEL_ONE } };

// the effects path: the frames as floats, the front pair that goes into the reverb and the reverb of it
static float wide[CHUNK * SPA_AUDIO_MAX_CHANNELS];
static float front_l[CHUNK];
static float front_r[CHUNK];
static float wet_l[CHUNK];
static float wet_r[CHUNK];

// the levels of the block of RAMP frames that went out last and their step per block, and the effects that run
struct levels {
	float    at[OUT_LEVELS];
	float    step[OUT_LEVELS];
	uint32_t crush;
	bool     ramp;
	bool     bass;
	bool     width;
	bool     mix;
};

// runs on the loop thread, only the first failure is reported
static void fail(const char* what, const char* detail) {
	if(atomic_exchange(&out.failed, true)) {
		return;
	}

	if(detail) {
		report("pipewire: %s: %s", what, detail);
	} else {
		report("pipewire: %s", what);
	}

	atomic_store(&out.interrupt, true);
	ring_wake(&out.ring);
	out.wake();
}

static void on_core_error(void* data, uint32_t id, int seq, int res, const char* message) {
	if(id == PW_ID_CORE && res == -EPIPE) {
		fail("connection lost", nullptr);
	}
}

static const struct pw_core_events core_events = {
	.version = PW_VERSION_CORE_EVENTS,
	.error = on_core_error,
};

static void on_state(void* data, enum pw_stream_state old, enum pw_stream_state state, const char* error) {
	if(state == PW_STREAM_STATE_ERROR) {
		fail("stream", error);
	} else if(state == PW_STREAM_STATE_UNCONNECTED) {
		fail("stream disconnected", nullptr);
	}
}

static uint32_t min_u32(uint32_t a, uint32_t b) {
	return a < b ? a : b;
}

static void split(uint32_t n) {
	uint32_t ch = out.format.channels;
	uint32_t i;

	if(ch == 1) {
		memcpy(front_l, wide, n * sizeof(*wide));
		memcpy(front_r, wide, n * sizeof(*wide));
		return;
	}

	for(i = 0; i < n; i++) {
		front_l[i] = wide[(size_t)i * ch + out.left];
		front_r[i] = wide[(size_t)i * ch + out.right];
	}
}

// mono gets the mean of the two sides of the reverb, the channels past the front pair stay dry
static void blend(uint32_t at, uint32_t n, float m) {
	uint32_t ch = out.format.channels;
	float* x = wide + (size_t)at * ch;
	const float* l = wet_l + at;
	const float* r = wet_r + at;
	float dry = 1.0f - m;
	float half = 0.5f * m;
	uint32_t i;

	if(ch == 1) {
		for(i = 0; i < n; i++) {
			x[i] = x[i] * dry + (l[i] + r[i]) * half;
		}

		return;
	}

	for(i = 0; i < n; i++) {
		float* f = x + (size_t)i * ch;

		f[out.left] = f[out.left] * dry + l[i] * m;
		f[out.right] = f[out.right] * dry + r[i] * m;
	}
}

static float next(struct levels* lv, enum out_level l) {
	lv->at[l] += lv->step[l];

	return lv->at[l];
}

// at most CHUNK frames, the levels up to the knee step while they load, the mix and the volume while they go out
static void effect_chunk(uint8_t* dst, const uint8_t* src, uint32_t frames, struct levels* lv) {
	uint32_t ch = out.format.channels;
	uint32_t block = lv->ramp ? RAMP : frames;
	struct clip c;
	uint32_t n;
	uint32_t i;

	for(i = 0; i < frames; i += n) {
		float* x = wide + (size_t)i * ch;

		n = min_u32(block, frames - i);
		out.ops.load(x, src + (size_t)i * out.stride, n * ch, next(lv, OUT_GAIN));
		if(lv->bass) {
			fx_bass(x, n, ch, next(lv, OUT_BASS));
		}

		if(lv->width) {
			fx_width(x, n, ch, out.left, out.right, next(lv, OUT_WIDTH));
		}

		clip_knee(&c, next(lv, OUT_KNEE));
		clip_floats(x, n * ch, &c);
		if(lv->crush) {
			fx_crush(x, n * ch, lv->crush);
		}
	}

	if(lv->mix) {
		split(frames);
		reverb_run(front_l, front_r, wet_l, wet_r, frames);
	}

	for(i = 0; i < frames; i += n) {
		n = min_u32(block, frames - i);
		if(lv->mix) {
			blend(i, n, next(lv, OUT_MIX));
		}

		out.ops.store(dst + (size_t)i * out.stride, wide + (size_t)i * ch, n * ch, next(lv, OUT_VOLUME));
	}
}

// the gain, the clip and the volume alone, in the format of the stream
static void level_blocks(uint8_t* dst, const uint8_t* src, uint32_t frames, struct levels* lv) {
	uint32_t ch = out.format.channels;
	uint32_t block = lv->ramp ? RAMP : frames;
	struct clip c;
	uint32_t n;

	for(; frames; frames -= n) {
		n = min_u32(frames, block);
		clip_knee(&c, next(lv, OUT_KNEE));
		out.ops.scale(dst, src, n * ch, next(lv, OUT_GAIN), next(lv, OUT_VOLUME), &c);
		dst += (size_t)n * out.stride;
		src += (size_t)n * out.stride;
	}
}

// runs on the realtime thread, a new value is reached in steps over the buffer, a single step would click
// an effect runs while it is on or on its way off, the bass and the reverb start from silence
static void amplify(uint8_t* dst, const uint8_t* src, uint32_t frames) {
	float blocks = (float)((frames + RAMP - 1) / RAMP);
	struct levels lv = { .crush = atomic_load_explicit(&out.crush, memory_order_relaxed) };
	uint32_t want[OUT_LEVELS];
	uint32_t n;
	int i;

	for(i = 0; i < OUT_LEVELS; i++) {
		want[i] = atomic_load_explicit(&out.level[i], memory_order_relaxed);
	}

	want[OUT_MIX] = out.reverb_ok ? want[OUT_MIX] : 0;
	// without frames to spread a change over the levels jump, but for the two that start from silence
	if(!frames) {
		for(i = 0; i < OUT_LEVELS; i++) {
			out.now[i] = i == OUT_BASS || i == OUT_MIX ? out.now[i] : want[i];
		}

		return;
	}

	for(i = 0; i < OUT_LEVELS; i++) {
		float from = (float)out.now[i] / LEVEL_ONE;

		lv.ramp = lv.ramp || want[i] != out.now[i];
		lv.at[i] = from;
		lv.step[i] = ((float)want[i] / LEVEL_ONE - from) / blocks;
	}

	lv.bass = want[OUT_BASS] || out.now[OUT_BASS];
	lv.width = out.format.channels > 1 && (want[OUT_WIDTH] != LEVEL_ONE || out.now[OUT_WIDTH] != LEVEL_ONE);
	lv.mix = want[OUT_MIX] || out.now[OUT_MIX];
	if(lv.bass && !out.now[OUT_BASS]) {
		fx_mute();
	}

	if(lv.mix && !out.now[OUT_MIX]) {
		reverb_mute();
	}

	memcpy(out.now, want, sizeof(out.now));
	if(!lv.bass && !lv.width && !lv.mix && !lv.crush) {
		if(!lv.ramp && want[OUT_GAIN] == LEVEL_ONE && want[OUT_KNEE] == LEVEL_ONE && want[OUT_VOLUME] == LEVEL_ONE) {
			memcpy(dst, src, (size_t)frames * out.stride);
		} else {
			level_blocks(dst, src, frames, &lv);
		}

		return;
	}

	for(; frames; frames -= n) {
		n = min_u32(frames, CHUNK);
		effect_chunk(dst, src, n, &lv);
		dst += (size_t)n * out.stride;
		src += (size_t)n * out.stride;
	}
}

// the reverb rings on over silence after the last frame, true once it has gone quiet
static bool ring_out(uint8_t* dst, uint32_t frames) {
	uint32_t ch = out.format.channels;
	float m = (float)out.now[OUT_MIX] / LEVEL_ONE;
	float v = (float)out.now[OUT_VOLUME] / LEVEL_ONE;
	float peak = 0.0f;
	uint32_t n;
	uint32_t i;

	for(; frames; frames -= n) {
		n = min_u32(frames, CHUNK);
		memset(front_l, 0, n * sizeof(*front_l));
		memset(front_r, 0, n * sizeof(*front_r));
		memset(wide, 0, (size_t)n * ch * sizeof(*wide));
		reverb_run(front_l, front_r, wet_l, wet_r, n);
		blend(0, n, m);
		for(i = 0; i < n * ch; i++) {
			float a = fabsf(wide[i]) * v;

			peak = a > peak ? a : peak;
		}

		out.ops.store(dst, wide, n * ch, v);
		dst += (size_t)n * out.stride;
		out.tail = out.tail > n ? out.tail - n : 0;
	}

	if(peak < TAIL_FLOOR) {
		out.tail = 0;
	}

	return !out.tail;
}

// runs on the realtime thread, takes no lock and makes no call that blocks
static void on_process(void* data) {
	struct pw_buffer* b = pw_stream_dequeue_buffer(out.stream);
	struct spa_data* d;
	const uint8_t* src;
	uint32_t skipped;
	uint32_t want;
	uint32_t have;
	bool draining;

	if(!b) {
		return;
	}

	d = &b->buffer->datas[0];
	if(!d->data) {
		pw_stream_queue_buffer(out.stream, b);
		return;
	}

	want = d->maxsize / out.stride;
	if(b->requested && b->requested < want) {
		want = (uint32_t)b->requested;
	}

	// draining is read before the ring, every frame committed ahead of it is then visible
	draining = atomic_load(&out.draining);
	skipped = ring_drop(&out.ring) / out.stride;
	have = ring_readable(&out.ring, &src) / out.stride;
	if(have > want) {
		have = want;
	}

	amplify(d->data, src, have);
	ring_consume(&out.ring, have * out.stride);
	if(skipped + have) {
		atomic_fetch_add_explicit(&out.played, skipped + have, memory_order_relaxed);
	}

	// the frames past the end of the queue are silence, or the reverb ringing on into it
	if(have < want) {
		uint8_t* rest = (uint8_t*)d->data + (size_t)have * out.stride;
		bool quiet = true;

		if(draining && out.now[OUT_MIX] && out.tail) {
			quiet = ring_out(rest, want - have);
		} else {
			memset(rest, 0, (size_t)(want - have) * out.stride);
		}

		if(!have && draining && quiet && !atomic_load_explicit(&out.drain_sent, memory_order_relaxed)) {
			atomic_store(&out.drain_sent, true);
			pw_loop_signal_event(out.events, out.drain);
		}
	}

	d->chunk->offset = 0;
	d->chunk->stride = (int32_t)out.stride;
	d->chunk->size = want * out.stride;
	pw_stream_queue_buffer(out.stream, b);
}

// the stream that asked may have been replaced since, the one in its place has not asked
static void on_drain(void* data, uint64_t count) {
	if(out.stream && atomic_load(&out.drain_sent)) {
		pw_stream_flush(out.stream, true);
	}
}

static void on_drained(void* data) {
	atomic_store(&out.drained, true);
	out.wake();
}

static const struct pw_stream_events stream_events = {
	.version = PW_VERSION_STREAM_EVENTS,
	.state_changed = on_state,
	.process = on_process,
	.drained = on_drained,
};

static bool open_core(void) {
	out.loop = pw_thread_loop_new("nusic", nullptr);
	if(!out.loop) {
		report("pw_thread_loop_new: %s", strerror(errno));
		return false;
	}

	out.events = pw_thread_loop_get_loop(out.loop);
	out.context = pw_context_new(out.events, nullptr, 0);
	if(!out.context) {
		report("pw_context_new: %s", strerror(errno));
		return false;
	}

	out.core = pw_context_connect(out.context, nullptr, 0);
	if(!out.core) {
		report("pw_context_connect: %s", strerror(errno));
		return false;
	}

	pw_core_add_listener(out.core, &out.core_hook, &core_events, nullptr);
	out.drain = pw_loop_add_event(out.events, on_drain, nullptr);
	if(!out.drain) {
		report("pw_loop_add_event: %s", strerror(errno));
		return false;
	}

	if(pw_thread_loop_start(out.loop) < 0) {
		report("pw_thread_loop_start: %s", strerror(errno));
		return false;
	}

	return true;
}

// failed is set again when the connection does not come up, so the caller knows to call out_init once more
bool out_init(void (*wake)(void)) {
	if(!out.ring_ready) {
		ring_init(&out.ring);
		out.ring_ready = true;
	}

	out.wake = wake;
	atomic_store(&out.failed, false);
	pw_init(nullptr, nullptr);
	if(open_core()) {
		return true;
	}

	atomic_store(&out.failed, true);

	return false;
}

static void close_stream(void) {
	spa_hook_remove(&out.stream_hook);
	pw_stream_destroy(out.stream);
	out.stream = nullptr;
	ring_unmap(&out.ring);
}

// leaves the state ready for another out_init
void out_fini(void) {
	if(out.loop) {
		pw_thread_loop_stop(out.loop);
	}

	if(out.stream) {
		close_stream();
	}

	if(out.core) {
		pw_core_disconnect(out.core);
		out.core = nullptr;
	}

	if(out.context) {
		pw_context_destroy(out.context);
		out.context = nullptr;
	}

	if(out.loop) {
		pw_thread_loop_destroy(out.loop);
		out.loop = nullptr;
	}

	pw_deinit();
}

// the loop lock is held, the stream is declared at the rate of the file times the speed
// pipewire resamples it from there, so the pitch moves with the speed
static bool open_stream(const struct spa_audio_info_raw* fmt, uint32_t stride, uint32_t speed) {
	uint8_t buf[1024];
	struct spa_pod_builder b = SPA_POD_BUILDER_INIT(buf, sizeof(buf));
	const struct spa_pod* params[1];
	struct pw_properties* props;
	struct spa_audio_info_raw wire = *fmt;
	struct gain_ops ops;
	uint64_t bytes;
	uint32_t i;
	int r;

	wire.rate = (uint32_t)(((uint64_t)fmt->rate * speed + 500000) / 1000000);
	bytes = (uint64_t)wire.rate * stride * RING_SECONDS;
	if(atomic_load(&out.failed) || !gain_for(fmt->format, &ops) || !wire.rate || !ring_map(&out.ring, bytes < RING_MAX ? (uint32_t)bytes : RING_MAX)) {
		return false;
	}

	// node.rate lets pipewire run the graph at the rate of the stream where the device allows it
	props = pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio",
	                          PW_KEY_MEDIA_CATEGORY, "Playback",
	                          PW_KEY_MEDIA_ROLE, "Music",
	                          PW_KEY_APP_NAME, "nusic",
	                          PW_KEY_NODE_NAME, "nusic",
	                          nullptr);
	if(props) {
		pw_properties_setf(props, PW_KEY_NODE_RATE, "1/%u", wire.rate);
	}

	out.stream = pw_stream_new(out.core, "nusic", props);
	if(!out.stream) {
		report("pw_stream_new: %s", strerror(errno));
		ring_unmap(&out.ring);
		return false;
	}

	out.format = *fmt;
	out.ops = ops;
	out.stride = stride;
	out.left = 0;
	out.right = fmt->channels > 1 ? 1 : 0;
	for(i = 0; i < fmt->channels; i++) {
		if(fmt->position[i] == SPA_AUDIO_CHANNEL_FL) {
			out.left = i;
		} else if(fmt->position[i] == SPA_AUDIO_CHANNEL_FR) {
			out.right = i;
		}
	}

	// the reverb and the bass follow the rate of the stream, so they sound the same at every speed
	out.reverb_ok = reverb_rate(wire.rate, CHUNK);
	if(!out.reverb_ok && !out.reverb_warned) {
		report("warning: reverb: %s, the reverb is off", strerror(ENOMEM));
		out.reverb_warned = true;
	}

	fx_rate(wire.rate);
	fx_mute();
	for(i = 0; i < OUT_LEVELS; i++) {
		out.now[i] = atomic_load(&out.level[i]);
	}

	out.now[OUT_MIX] = out.reverb_ok ? out.now[OUT_MIX] : 0;
	out.tail = TAIL_SECONDS * wire.rate;
	out.reserve = out.ring.size / RESERVE_DIV / stride * stride;
	out.urgent = 0;
	atomic_store(&out.drain_sent, false);
	atomic_store(&out.played, 0);
	atomic_store(&out.draining, false);
	atomic_store(&out.drained, false);
	pw_stream_add_listener(out.stream, &out.stream_hook, &stream_events, nullptr);
	params[0] = spa_format_audio_raw_build(&b, SPA_PARAM_EnumFormat, &wire);
	r = pw_stream_connect(out.stream, PW_DIRECTION_OUTPUT, PW_ID_ANY,
	                      (enum pw_stream_flags)(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS),
	                      params, 1);
	if(r < 0) {
		report("pw_stream_connect: %s", spa_strerror(r));
		close_stream();
		return false;
	}

	return true;
}

bool out_open(const struct spa_audio_info_raw* fmt, uint32_t stride, uint32_t speed) {
	bool ok;

	pw_thread_loop_lock(out.loop);
	if(out.stream) {
		close_stream();
	}

	ok = open_stream(fmt, stride, speed);
	pw_thread_loop_unlock(out.loop);

	return ok;
}

void out_close(void) {
	if(!out.stream) {
		return;
	}

	pw_thread_loop_lock(out.loop);
	close_stream();
	pw_thread_loop_unlock(out.loop);
}

bool out_is_open(void) {
	return out.stream != nullptr;
}

bool out_matches(const struct spa_audio_info_raw* fmt) {
	return out.stream && fmt->format == out.format.format && fmt->rate == out.format.rate && fmt->channels == out.format.channels
	       && !memcmp(fmt->position, out.format.position, fmt->channels * sizeof(*fmt->position));
}

// the frames that may be written now, urgent bytes of them may come out of the reserve
static uint32_t writable(uint8_t** dst) {
	uint32_t room = ring_writable(&out.ring, dst);
	uint32_t open = room > out.reserve ? room - out.reserve : 0;

	if(open < out.urgent) {
		open = room < out.urgent ? room : out.urgent;
	}

	return open / out.stride;
}

uint32_t out_wait(uint8_t** dst) {
	uint32_t room;

	if(atomic_load(&out.interrupt) || atomic_load(&out.failed)) {
		return 0;
	}

	room = writable(dst);
	if(room) {
		return room;
	}

	if(!ring_wait(&out.ring, out.ring.size / 2, &out.interrupt)) {
		return 0;
	}

	return writable(dst);
}

void out_commit(uint32_t frames) {
	uint32_t bytes = frames * out.stride;

	ring_commit(&out.ring, bytes);
	out.urgent = bytes < out.urgent ? out.urgent - bytes : 0;
}

// pipewire holds up to a quantum of its own, that goes too
void out_flush(void) {
	ring_flush(&out.ring);
	out.urgent = out.reserve / URGENT_DIV / out.stride * out.stride;
	pw_thread_loop_lock(out.loop);
	pw_stream_flush(out.stream, false);
	pw_thread_loop_unlock(out.loop);
}

void out_drain(void) {
	atomic_store(&out.draining, true);
}

bool out_drained(void) {
	return atomic_load(&out.drained);
}

void out_pause(bool paused) {
	if(!out.loop) {
		return;
	}

	pw_thread_loop_lock(out.loop);
	if(out.stream) {
		pw_stream_set_active(out.stream, !paused);
	}

	pw_thread_loop_unlock(out.loop);
}

void out_level(enum out_level l, float v) {
	atomic_store(&out.level[l], (uint32_t)(v * LEVEL_ONE + 0.5f));
}

void out_crush(uint32_t bits) {
	atomic_store(&out.crush, bits);
}

void out_interrupt(bool on) {
	atomic_store(&out.interrupt, on);
	if(on) {
		ring_wake(&out.ring);
	}
}

uint64_t out_played(void) {
	return atomic_load_explicit(&out.played, memory_order_relaxed);
}

bool out_failed(void) {
	return atomic_load(&out.failed);
}
