#pragma once

#include "library.h"
#include "player.h"

#include <curses.h>
#include <pthread.h>
#include <time.h>

#define ACCENT COLOR_PAIR(1)

enum {
	ROW_ALBUM,
	ROW_TRACK,
	ROW_SPACE,
};

// the controls of the play bar in the order they sit, by page, then column, then row
// the playback page has gain over volume left and rate over reverb right, the effects page bass over clip and width over crush
enum control {
	CTL_NONE,
	CTL_GAIN,
	CTL_VOLUME,
	CTL_SPEED,
	CTL_REVERB,
	CTL_BASS,
	CTL_CLIP,
	CTL_WIDTH,
	CTL_CRUSH,
};

#define CTL_ROWS  2
#define CTL_COLS  2
#define CTL_PAGES 2

// the columns of a value, the rate takes one more for +0.8 st
#define VALUE_W 6
#define RATE_W  7

// in the order they sit on the screen
enum pane {
	PANE_ARTISTS,
	PANE_PAGE,
	PANE_QUEUE,
	PANES,
};

// every glyph is in code page 437, so the linux console font has it
struct glyphs {
	const char* prev;
	const char* next;
	const char* play;
	const char* pause;
	const char* now;
	const char* select;
	const char* elapsed;
	const char* knob;
	const char* repeat;
	const char* lower;
	const char* raise;
};

struct row {
	uint32_t id;
	uint8_t  kind;
};

struct list {
	int top;
	int sel;
	int count;
};

// side is the inner width of the artists pane, rows the height of every pane
// the page and the queue share the main_w columns from main_x on, side by side when split,
// otherwise only tab shows, x and w give every pane its columns either way
// the hit boxes of the titles and of the bar are set when they are drawn
// ctl_x is where a column of controls starts, 0 when the controls do not show, ctl_end the column after its last hit box
// lower_x and raise_x are the arrows either side of a value, 0 without them, the title of a page of controls ends before tab_end
struct screen {
	const struct library* lib;
	const struct glyphs*  g;
	struct row*           page_rows;
	struct play_status    s;
	struct list           lists[PANES];
	pthread_mutex_t       msg_lock;
	char                  msg_in[256];
	char                  msg[256];
	struct timespec       click_time;
	int                   click_row;
	int                   notify;
	int                   w;
	int                   h;
	int                   side;
	int                   main_x;
	int                   main_w;
	int                   rows;
	int                   x[PANES];
	int                   pane_w[PANES];
	int                   title_x[PANES];
	int                   title_end[PANES];
	int                   prev_x;
	int                   play_x;
	int                   next_x;
	int                   repeat_x;
	int                   bar_x;
	int                   bar_w;
	int                   ctl_x[CTL_COLS];
	int                   ctl_end[CTL_COLS];
	int                   value_x[CTL_COLS];
	int                   lower_x[CTL_COLS];
	int                   raise_x[CTL_COLS];
	int                   tab_x[CTL_PAGES];
	int                   tab_end[CTL_PAGES];
	int                   ctl_page;
	uint32_t              bar_ms;
	enum pane             focus;
	enum pane             tab;
	enum pane             click_pane;
	bool                  split;
	bool                  semitones;
	bool                  quit;
};

extern struct screen ui;

int clamp(int v, int lo, int hi);
bool too_small(void);
bool shown(enum pane p);
// draws everything, draw_bar only the play bar
void draw(void);
void draw_bar(void);
