#include "conf.h"

#include "path.h"
#include "player.h"
#include "report.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CONF_MAX 8192

// the config that the first run writes, the default of every key is read from it
static const char defaults[] = "gain-default=0\n"
                               "volume-default=100\n"
                               "rate-default=0st\n"
                               "rate-default-unit=st\n"
                               "reverb-default=0\n"
                               "reverb-model=freeverb\n"
                               "bass-default=0\n"
                               "clip-default=1\n"
                               "width-default=100\n"
                               "crush-default=off\n"
                               "always-tabbed=false\n"
                               "sort-ignore-articles=false\n";

struct conf conf;

static bool blank(char c) {
	return c == ' ' || c == '\t' || c == '\r';
}

static char* trim(char* s) {
	char* end;

	while(blank(*s)) {
		s++;
	}

	end = s + strlen(s);
	while(end > s && blank(end[-1])) {
		end--;
	}

	*end = 0;

	return s;
}

static bool flag(const char* v, bool* out) {
	bool on = !strcmp(v, "true");

	if(!on && strcmp(v, "false")) {
		return false;
	}

	*out = on;

	return true;
}

static bool unit(const char* v, bool* semitones) {
	bool st = !strcmp(v, "st");

	if(!st && strcmp(v, "x")) {
		return false;
	}

	*semitones = st;

	return true;
}

// an optional sign, digits and at most places digits after a point, in units of 10^-places
// the first len bytes of v, more than 6 digits before the point do not fit
static bool fixed(const char* v, size_t len, int places, int* out) {
	const char* end = v + len;
	int n = 0;
	int ints = 0;
	int frac = -1;
	bool neg = v < end && *v == '-';

	if(v < end && (*v == '-' || *v == '+')) {
		v++;
	}

	for(; v < end; v++) {
		if(*v == '.' && frac < 0) {
			frac = 0;
			continue;
		}

		if(*v < '0' || *v > '9' || (frac < 0 && ++ints > 6) || (frac >= 0 && ++frac > places)) {
			return false;
		}

		n = n * 10 + (*v - '0');
	}

	if(!ints && frac <= 0) {
		return false;
	}

	for(frac = frac < 0 ? 0 : frac; frac < places; frac++) {
		n *= 10;
	}

	*out = neg ? -n : n;

	return true;
}

static bool whole(const char* v, int lo, int hi, int* out) {
	int n;

	if(!fixed(v, strlen(v), 0, &n) || n < lo || n > hi) {
		return false;
	}

	*out = n;

	return true;
}

// 0 to 1 in hundredths, the knee of the soft clip
static bool knee(const char* v, int* out) {
	int n;

	if(!fixed(v, strlen(v), 2, &n) || n < 0 || n > CLIP_HARD) {
		return false;
	}

	*out = n;

	return true;
}

// 0.50x to 2.00x in hundredths, or -12st to 12st in tenths of a semitone
static bool rate(const char* v, int* speed) {
	size_t len = strlen(v);
	int n;

	if(len > 2 && !strcmp(v + len - 2, "st")) {
		if(!fixed(v, len - 2, 1, &n) || n < PITCH_MIN || n > PITCH_MAX) {
			return false;
		}

		*speed = (int)lround(exp2((double)n / 120.0) * SPEED_UNITY);
		return true;
	}

	if(len < 2 || v[len - 1] != 'x' || *v < '0' || *v > '9' || !fixed(v, len - 1, 2, &n)) {
		return false;
	}

	if(n < SPEED_MIN / 10000 || n > SPEED_MAX / 10000) {
		return false;
	}

	*speed = n * 10000;

	return true;
}

// a bit depth or off, as a level of the crush
static bool crush(const char* v, int* level) {
	int bits;

	if(!strcmp(v, "off")) {
		*level = 0;
		return true;
	}

	if(!whole(v, 1, CRUSH_MAX, &bits)) {
		return false;
	}

	*level = CRUSH_MAX + 1 - bits;

	return true;
}

static bool model(const char* v, enum reverb_model* out) {
	if(!strcmp(v, "freeverb")) {
		*out = REVERB_FREEVERB;
	} else if(!strcmp(v, "plate")) {
		*out = REVERB_PLATE;
	} else if(!strcmp(v, "hall")) {
		*out = REVERB_HALL;
	} else {
		return false;
	}

	return true;
}

static bool set(const char* path, unsigned line, const char* key, const char* v) {
	const char* expected;
	bool ok;

	if(!strcmp(key, "gain-default")) {
		ok = whole(v, GAIN_MIN, GAIN_MAX, &conf.level[LEVEL_GAIN]);
		expected = "-40 to 24";
	} else if(!strcmp(key, "volume-default")) {
		ok = whole(v, 0, VOLUME_MAX, &conf.level[LEVEL_VOLUME]);
		expected = "0 to 100";
	} else if(!strcmp(key, "rate-default")) {
		ok = rate(v, &conf.speed);
		expected = "0.50x to 2.00x or -12st to 12st";
	} else if(!strcmp(key, "rate-default-unit")) {
		ok = unit(v, &conf.semitones);
		expected = "x or st";
	} else if(!strcmp(key, "reverb-default")) {
		ok = whole(v, 0, REVERB_MAX, &conf.level[LEVEL_REVERB]);
		expected = "0 to 100";
	} else if(!strcmp(key, "reverb-model")) {
		ok = model(v, &conf.reverb_model);
		expected = "freeverb, plate or hall";
	} else if(!strcmp(key, "bass-default")) {
		ok = whole(v, 0, BASS_MAX, &conf.level[LEVEL_BASS]);
		expected = "0 to 24";
	} else if(!strcmp(key, "clip-default")) {
		ok = knee(v, &conf.level[LEVEL_CLIP]);
		expected = "0 to 1";
	} else if(!strcmp(key, "width-default")) {
		ok = whole(v, 0, WIDTH_MAX, &conf.level[LEVEL_WIDTH]);
		expected = "0 to 200";
	} else if(!strcmp(key, "crush-default")) {
		ok = crush(v, &conf.level[LEVEL_CRUSH]);
		expected = "off or 1 to 12";
	} else if(!strcmp(key, "always-tabbed")) {
		ok = flag(v, &conf.always_tabbed);
		expected = "true or false";
	} else if(!strcmp(key, "sort-ignore-articles")) {
		ok = flag(v, &conf.sort_ignore_articles);
		expected = "true or false";
	} else {
		report("%s:%u: unknown key '%s'", path, line, key);
		return false;
	}

	if(!ok) {
		report("%s:%u: %s: invalid value '%s', expected %s", path, line, key, v, expected);
	}

	return ok;
}

// text ends with a 0 byte and is cut up in place, every line that cannot be used is reported
static bool parse(const char* path, char* text) {
	unsigned line = 0;
	bool ok = true;
	char* next;

	for(; *text; text = next) {
		char* end = strchr(text, '\n');
		char* key;
		char* eq;

		line++;
		next = end ? end + 1 : text + strlen(text);
		if(end) {
			*end = 0;
		}

		key = trim(text);
		if(!*key || *key == '#') {
			continue;
		}

		eq = strchr(key, '=');
		if(!eq) {
			report("%s:%u: expected KEY=VALUE", path, line);
			ok = false;
			continue;
		}

		*eq = 0;
		if(!set(path, line, trim(key), trim(eq + 1))) {
			ok = false;
		}
	}

	return ok;
}

// nusic runs on the defaults either way, so a failure is a warning
static void write_defaults(char* path) {
	int fd;

	if(!make_parents(path)) {
		report("warning: mkdir %s: %s, the config is not written", path, strerror(errno));
		return;
	}

	fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
	if(fd < 0) {
		// another nusic wrote it in the meantime
		if(errno != EEXIST) {
			report("warning: open %s: %s, the config is not written", path, strerror(errno));
		}

		return;
	}

	if(write(fd, defaults, sizeof(defaults) - 1) < 0) {
		report("warning: write %s: %s, the config is not written", path, strerror(errno));
		unlink(path);
	}

	close(fd);
}

bool conf_load(void) {
	char path[PATH_MAX];
	char text[CONF_MAX + 1];
	struct stat st;
	size_t len = 0;
	ssize_t r = 0;
	int fd;

	memcpy(text, defaults, sizeof(defaults));
	parse("defaults", text);
	if(!nusic_path(path, sizeof(path), "XDG_CONFIG_HOME", ".config", "config", "the config")) {
		return false;
	}

	fd = open(path, O_RDONLY | O_CLOEXEC);
	if(fd < 0 && errno == ENOENT) {
		write_defaults(path);
		return true;
	}

	if(fd < 0) {
		report("open %s: %s", path, strerror(errno));
		return false;
	}

	if(fstat(fd, &st) == 0 && st.st_size > CONF_MAX) {
		report("%s: is %lld bytes, the maximum is %d", path, (long long)st.st_size, CONF_MAX);
		close(fd);
		return false;
	}

	while(len < CONF_MAX && (r = read(fd, text + len, CONF_MAX - len)) > 0) {
		len += (size_t)r;
	}

	if(r < 0) {
		report("read %s: %s", path, strerror(errno));
		close(fd);
		return false;
	}

	close(fd);
	text[len] = 0;

	return parse(path, text);
}
