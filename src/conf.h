#pragma once

#include "reverb.h"

// what the config sets, conf_load fills it before anything reads it
// the startup values of the sliders are in the units of the player, the speed in millionths
struct conf {
	double            knee;
	int               gain;
	int               speed;
	int               volume;
	int               reverb;
	enum reverb_model reverb_model;
	bool              soft_clip;
	bool              semitones;
	bool              always_tabbed;
	bool              sort_ignore_articles;
};

extern struct conf conf;

// reads $XDG_CONFIG_HOME/nusic/config, a config that does not exist is written with every key at its default
// false when the config cannot be read or has a line that cannot be used, which is reported
bool conf_load(void);
