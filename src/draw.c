#include "screen.h"
#include "text.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MIDDLE_W   28
#define LABEL_W    6
#define COLUMN_GAP 3

// how much of the controls fits beside a middle of MIDDLE_W columns
enum fit {
	FIT_BUTTONS,
	FIT_LABELS,
	FIT_VALUES,
	FIT_NONE,
};

// the width of the left column of controls, without them the title keeps the width of the values
static const int column_w[] = {
	[FIT_BUTTONS] = LABEL_W + 1 + VALUE_W + 4,
	[FIT_LABELS] = LABEL_W + 1 + VALUE_W,
	[FIT_VALUES] = VALUE_W,
	[FIT_NONE] = VALUE_W,
};

static attr_t title_attr(enum pane p) {
	if(p == ui.focus) {
		return A_BOLD;
	}

	return shown(p) ? A_NORMAL : A_DIM;
}

// a title sits in the top border between two spaces and takes at most w columns
// returns the column after it
static int title(enum pane p, int x, int w, const char* s) {
	int end;

	attrset(title_attr(p));
	mvaddch(0, x, ' ');
	end = x + 1 + text(0, x + 1, w - 2, s, false);
	mvaddch(0, end, ' ');
	attrset(A_NORMAL);
	ui.title_x[p] = x;
	ui.title_end[p] = end + 1;

	return end + 1;
}

static void divider(int x) {
	mvvline(1, x, ACS_VLINE, ui.rows);
	mvaddch(0, x, ACS_TTEE);
	mvaddch(ui.h - 4, x, ACS_BTEE);
}

// without the split the two titles of the main pane are its tabs, the one that does not show is dim
static void draw_frame(void) {
	const char* name = ui.lib->artists[ui.lists[PANE_ARTISTS].sel].name;
	int sep = ui.h - 4;
	int x;

	mvhline(0, 1, ACS_HLINE, ui.w - 2);
	mvhline(sep, 1, ACS_HLINE, ui.w - 2);
	mvhline(ui.h - 1, 1, ACS_HLINE, ui.w - 2);
	mvvline(1, 0, ACS_VLINE, ui.h - 2);
	mvvline(1, ui.w - 1, ACS_VLINE, ui.h - 2);
	mvaddch(0, 0, ACS_ULCORNER);
	mvaddch(0, ui.w - 1, ACS_URCORNER);
	mvaddch(sep, 0, ACS_LTEE);
	mvaddch(sep, ui.w - 1, ACS_RTEE);
	mvaddch(ui.h - 1, 0, ACS_LLCORNER);
	mvaddch(ui.h - 1, ui.w - 1, ACS_LRCORNER);
	divider(ui.side + 1);
	title(PANE_ARTISTS, 2, ui.side - 1, "album artists");
	if(ui.split) {
		divider(ui.x[PANE_QUEUE] - 1);
		title(PANE_PAGE, ui.main_x + 1, ui.pane_w[PANE_PAGE] - 2, name);
		title(PANE_QUEUE, ui.x[PANE_QUEUE] + 1, ui.pane_w[PANE_QUEUE] - 2, "queue");
	} else {
		x = title(PANE_PAGE, ui.main_x + 1, ui.main_w - 10, name);
		title(PANE_QUEUE, x + 1, 7, "queue");
	}

	if(ui.msg[0]) {
		mvaddch(ui.h - 1, 2, ' ');
		x = 3 + text_tail(ui.h - 1, 3, ui.w - 6, ui.msg);
		mvaddch(ui.h - 1, x, ' ');
	}
}

static attr_t row_attr(bool selected, bool pane_focused) {
	if(!selected) {
		return A_NORMAL;
	}

	return pane_focused ? A_REVERSE : A_BOLD;
}

static void draw_artists(void) {
	const struct list* l = &ui.lists[PANE_ARTISTS];
	int i;

	for(i = l->top; i < l->count && i < l->top + ui.rows; i++) {
		int y = 1 + i - l->top;
		bool selected = i == l->sel;

		attrset(row_attr(selected, ui.focus == PANE_ARTISTS));
		text(y, 1, 1, selected ? ui.g->select : " ", true);
		text(y, 2, ui.side - 1, ui.lib->artists[i].name, true);
	}

	attrset(A_NORMAL);
}

// marker 1 column, year or number 4, gap 2, title, duration 8
static void draw_page(void) {
	const struct list* l = &ui.lists[PANE_PAGE];
	char dur[16];
	int x = ui.x[PANE_PAGE];
	int w = ui.pane_w[PANE_PAGE];
	int title_w = w - 15;
	int i;

	for(i = l->top; i < l->count && i < l->top + ui.rows; i++) {
		const struct row* r = &ui.page_rows[i];
		int y = 1 + i - l->top;
		bool selected = i == l->sel;
		attr_t attr = row_attr(selected, ui.focus == PANE_PAGE);

		if(r->kind == ROW_SPACE) {
			continue;
		}

		if(r->kind == ROW_ALBUM) {
			const struct album* al = &ui.lib->albums[r->id];

			attrset(attr | A_BOLD);
			text(y, x, 1, selected ? ui.g->select : " ", true);
			if(al->year) {
				printw("%4u  ", al->year);
			} else {
				addstr("      ");
			}

			text(y, x + 7, w - 7, al->title, true);
		} else {
			const struct track* t = &ui.lib->tracks[r->id];
			bool playing = t == ui.s.track;

			time_text(dur, sizeof(dur), t->duration);
			attrset(playing ? attr | ACCENT | A_BOLD : attr);
			text(y, x, 1, selected ? ui.g->select : " ", true);
			if(playing) {
				addstr("   ");
				text(y, x + 4, 1, ui.g->now, true);
				addstr("  ");
			} else if(t->number) {
				printw("%4u  ", t->number);
			} else {
				addstr("      ");
			}

			text(y, x + 7, title_w, t->title, true);
			mvprintw(y, x + 7 + title_w, "%7s ", t->duration ? dur : "");
		}
	}

	attrset(A_NORMAL);
}

// marker 1 column, playing mark 1, gap 1, title, duration 8
static void draw_queue(void) {
	const struct list* l = &ui.lists[PANE_QUEUE];
	char dur[16];
	int x = ui.x[PANE_QUEUE];
	int title_w = ui.pane_w[PANE_QUEUE] - 11;
	int i;

	for(i = l->top; i < l->count && i < l->top + ui.rows; i++) {
		const struct track* t = ui.s.queue[i].track;
		int y = 1 + i - l->top;
		bool selected = i == l->sel;
		bool playing = ui.s.track && (uint32_t)i == ui.s.index;
		attr_t attr = row_attr(selected, ui.focus == PANE_QUEUE);

		time_text(dur, sizeof(dur), t->duration);
		attrset(playing ? attr | ACCENT | A_BOLD : attr);
		text(y, x, 1, selected ? ui.g->select : " ", true);
		text(y, x + 1, 1, playing ? ui.g->now : " ", true);
		addch(' ');
		text(y, x + 3, title_w, t->title, true);
		mvprintw(y, x + 3 + title_w, "%7s ", t->duration ? dur : "");
	}

	attrset(A_NORMAL);
}

// a pitch between two semitones shows its tenth, past 10 st without the space so that it fits RATE_W
static void speed_text(char* buf, size_t size, int speed) {
	int v;
	int tenths;

	if(!ui.semitones) {
		v = speed_ratio(speed);
		snprintf(buf, size, "%d.%02dx", v / 100, v % 100);
		return;
	}

	v = speed_pitch(speed);
	tenths = abs(v);
	if(!(v % 10)) {
		snprintf(buf, size, v ? "%+d st" : "%d st", v / 10);
	} else {
		snprintf(buf, size, tenths < 100 ? "%c%d.%d st" : "%c%d.%dst", v < 0 ? '-' : '+', tenths / 10, tenths % 10);
	}
}

static int block_w(enum fit f) {
	return 2 * column_w[f] + RATE_W - VALUE_W + COLUMN_GAP;
}

// label, gap 1, then the value between two arrows a space from it, the right column is as much wider as RATE_W is
static void place_controls(enum fit f) {
	int x = ui.w - 2 - block_w(f);
	int col;

	for(col = 0; col < CTL_COLS; col++) {
		int vw = col ? RATE_W : VALUE_W;
		int v = f == FIT_VALUES ? x : x + LABEL_W + 1;

		ui.ctl_x[col] = x;
		ui.lower_x[col] = 0;
		ui.raise_x[col] = 0;
		ui.ctl_end[col] = v + vw;
		if(f == FIT_BUTTONS) {
			ui.lower_x[col] = v;
			v += 2;
			ui.raise_x[col] = v + vw + 1;
			ui.ctl_end[col] = ui.raise_x[col] + 2;
		}

		ui.value_x[col] = v;
		x += column_w[f] + vw - VALUE_W + COLUMN_GAP;
	}
}

static void draw_control(int y, int col, const char* label, const char* value, bool changed) {
	if(ui.value_x[col] > ui.ctl_x[col]) {
		attrset(A_DIM);
		mvaddstr(y, ui.ctl_x[col], label);
	}

	attrset(changed ? ACCENT | A_BOLD : A_NORMAL);
	mvprintw(y, ui.value_x[col], "%*s", col ? RATE_W : VALUE_W, value);
	if(ui.lower_x[col]) {
		attrset(A_BOLD);
		text(y, ui.lower_x[col], 1, ui.g->lower, false);
		text(y, ui.raise_x[col], 1, ui.g->raise, false);
	}

	attrset(A_NORMAL);
}

static bool changed(enum level l) {
	return ui.s.level[l] != player_level_neutral(l);
}

static void draw_playback(int y) {
	const int* v = ui.s.level;
	char buf[16];

	snprintf(buf, sizeof(buf), v[LEVEL_GAIN] ? "%+d dB" : "%d dB", v[LEVEL_GAIN]);
	draw_control(y, 0, "gain", buf, changed(LEVEL_GAIN));
	snprintf(buf, sizeof(buf), "%d%%", v[LEVEL_VOLUME]);
	draw_control(y + 1, 0, "volume", buf, changed(LEVEL_VOLUME));
	speed_text(buf, sizeof(buf), ui.s.speed);
	draw_control(y, 1, "rate", buf, ui.s.speed != SPEED_UNITY);
	snprintf(buf, sizeof(buf), "%d%%", v[LEVEL_REVERB]);
	draw_control(y + 1, 1, "reverb", buf, changed(LEVEL_REVERB));
}

static void draw_effects(int y) {
	const int* v = ui.s.level;
	char buf[16];

	snprintf(buf, sizeof(buf), v[LEVEL_BASS] ? "%+d dB" : "%d dB", v[LEVEL_BASS]);
	draw_control(y, 0, "bass", buf, changed(LEVEL_BASS));
	snprintf(buf, sizeof(buf), "0.%02d", v[LEVEL_CLIP]);
	draw_control(y + 1, 0, "clip", v[LEVEL_CLIP] == CLIP_HARD ? "hard" : buf, changed(LEVEL_CLIP));
	snprintf(buf, sizeof(buf), "%d%%", v[LEVEL_WIDTH]);
	draw_control(y, 1, "width", buf, changed(LEVEL_WIDTH));
	snprintf(buf, sizeof(buf), "%d bit", CRUSH_MAX + 1 - v[LEVEL_CRUSH]);
	draw_control(y + 1, 1, "crush", v[LEVEL_CRUSH] ? buf : "off", changed(LEVEL_CRUSH));
}

// the titles of the pages of controls end two columns before the right corner of the line above the bar
// the page that does not show is dim, like the tab of a pane
static void draw_tabs(void) {
	static const char* const titles[CTL_PAGES] = { "playback", "effects" };
	int x = ui.w - 2 - CTL_PAGES;
	int p;

	for(p = 0; p < CTL_PAGES; p++) {
		x -= (int)strlen(titles[p]) + 2;
	}

	for(p = 0; p < CTL_PAGES; p++) {
		attrset(p == ui.ctl_page ? A_NORMAL : A_DIM);
		mvprintw(ui.h - 4, x, " %s ", titles[p]);
		ui.tab_x[p] = x;
		ui.tab_end[p] = x + (int)strlen(titles[p]) + 2;
		x = ui.tab_end[p] + 1;
	}

	attrset(A_NORMAL);
}

static void draw_controls(int y) {
	if(ui.ctl_page) {
		draw_effects(y);
	} else {
		draw_playback(y);
	}

	draw_tabs();
}

// the title and the controls take blocks of the same width, so the middle sits on the centre column
// without the controls the title keeps the width of the values and the middle takes the rest
void draw_bar(void) {
	const struct play_status* s = &ui.s;
	char pos[16] = "";
	char dur[16] = "";
	char line[512];
	enum fit f = FIT_BUTTONS;
	int y = ui.h - 3;
	int side;
	int mx;
	int mw;
	int tw;
	int filled = 0;
	int i;

	while(f < FIT_NONE && ui.w - 8 - 2 * block_w(f) < MIDDLE_W) {
		f++;
	}

	side = block_w(f);
	mx = side + 4;
	mw = f == FIT_NONE ? ui.w - 6 - side : ui.w - 8 - 2 * side;
	attrset(A_NORMAL);
	mvhline(y, 1, ' ', ui.w - 2);
	mvhline(y + 1, 1, ' ', ui.w - 2);
	memset(ui.ctl_x, 0, sizeof(ui.ctl_x));
	memset(ui.tab_end, 0, sizeof(ui.tab_end));
	if(f != FIT_NONE) {
		place_controls(f);
		draw_controls(y);
	}

	if(s->track) {
		const struct album* al = &ui.lib->albums[s->track->album];

		time_text(pos, sizeof(pos), s->position);
		time_text(dur, sizeof(dur), s->track->duration);
		snprintf(line, sizeof(line), "%s - %s", s->track->artist, al->title);
		attrset(A_BOLD);
		text(y, 2, side, s->track->title, false);
		attrset(A_DIM);
		text(y + 1, 2, side, line, false);
		attrset(A_NORMAL);
	}

	// prev and next sit at the same distance either side of play, the repeat mark above the end of the duration
	ui.play_x = mx + (mw - 2) / 2;
	ui.prev_x = ui.play_x - 5;
	ui.next_x = ui.play_x + 5;
	ui.repeat_x = mx + mw - 1;
	text(y, ui.prev_x, 2, ui.g->prev, false);
	text(y, ui.play_x, 2, s->state == PLAY_PLAYING ? ui.g->pause : ui.g->play, false);
	text(y, ui.next_x, 2, ui.g->next, false);
	attrset(s->repeat == REPEAT_OFF ? A_DIM : ACCENT | A_BOLD);
	text(y, ui.repeat_x, 1, ui.g->repeat, false);
	if(s->repeat == REPEAT_TRACK) {
		addch('1');
	}

	attrset(A_NORMAL);
	tw = (int)strlen(dur) < 4 ? 4 : (int)strlen(dur);
	ui.bar_x = mx + tw + 1;
	ui.bar_w = mw - 2 * tw - 2;
	ui.bar_ms = s->track ? s->track->duration : 0;
	if(ui.bar_w < 4) {
		ui.bar_w = 0;
		return;
	}

	mvprintw(y + 1, mx, "%*s", tw, pos);
	mvprintw(y + 1, ui.bar_x + ui.bar_w + 1, "%s", dur);
	if(ui.bar_ms) {
		filled = (int)((uint64_t)s->position * (uint32_t)(ui.bar_w - 1) / ui.bar_ms);
		filled = filled > ui.bar_w - 1 ? ui.bar_w - 1 : filled;
	}

	attrset(ACCENT | A_BOLD);
	for(i = 0; i < filled; i++) {
		text(y + 1, ui.bar_x + i, 1, ui.g->elapsed, false);
	}

	if(s->track) {
		text(y + 1, ui.bar_x + filled, 1, ui.g->knob, false);
		filled++;
	}

	attrset(A_DIM);
	mvhline(y + 1, ui.bar_x + filled, ACS_HLINE, ui.bar_w - filled);
	attrset(A_NORMAL);
}

void draw(void) {
	erase();
	if(too_small()) {
		mvaddnstr(0, 0, "terminal is too small", ui.w);
		return;
	}

	draw_frame();
	draw_artists();
	if(shown(PANE_PAGE)) {
		draw_page();
	}

	if(shown(PANE_QUEUE)) {
		draw_queue();
	}

	draw_bar();
}
