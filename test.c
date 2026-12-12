#include <android/log.h>
#include <android_native_app_glue.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "CNFG.h"
#include "os_generic.h"
#include "rawdrawandroid/cnfa/CNFA.h"

#define CNFG3D
#define CNFG_IMPLEMENTATION
#include "CNFG.h"

#define CNFA_IMPLEMENTATION
#include "rawdrawandroid/cnfa/CNFA.h"

#define SAMPLE_RATE 44100
#define TRACK_COUNT 3
#define TRACK_LENGTH 192
#define PI 3.14159265358979323846

typedef struct
{
	const char * title;
	const char * artist;
	const char * album;
	int bpm;
	int root;
	int palette;
} Track;

static const Track tracks[TRACK_COUNT] = {
	{ "Midnight Transit", "Luma Avenue", "Afterglow", 92, 220, 0 },
	{ "Golden Hour", "Soft Current", "Sunroom Sessions", 108, 196, 1 },
	{ "Glass Gardens", "Mira Sol", "Quiet Patterns", 84, 246, 2 },
};

static struct CNFADriver * audio_driver;
static int is_playing = 1;
static int audio_suspended;
static int current_track;
static double song_position;
static double audio_phase;
static double bass_phase;
static double noise_seed = 0.731;
static og_mutex_t state_mutex;
static short screen_width;
static short screen_height;
static int touch_down;
static int touch_x;
static int touch_y;
static double last_frame_time;
static double frame_time;

static uint32_t palette[][5] = {
	{ 0x090B18FF, 0x15182EFF, 0x8B5CF6FF, 0xF2E9FFFF, 0xC4B5FDFF },
	{ 0x120D18FF, 0x261B30FF, 0xF97316FF, 0xFFF7EDFF, 0xFDBA74FF },
	{ 0x071619FF, 0x102D30FF, 0x14B8A6FF, 0xECFEFFFF, 0x5EEAD4FF },
};

static double clampd(double value, double low, double high)
{
	if (value < low) return low;
	if (value > high) return high;
	return value;
}

static int clampi(int value, int low, int high)
{
	if (value < low) return low;
	if (value > high) return high;
	return value;
}

static int in_rect(int x, int y, int x1, int y1, int x2, int y2)
{
	return x >= x1 && x <= x2 && y >= y1 && y <= y2;
}

static uint32_t alpha_color(uint32_t color, int alpha)
{
	return (color & 0xFFFFFF00u) | (uint32_t)clampi(alpha, 0, 255);
}

static void draw_text(const char *text, int x, int y, int scale, uint32_t color)
{
	CNFGColor(color);
	CNFGPenX = x;
	CNFGPenY = y;
	CNFGDrawText(text, scale);
}

static void draw_centered_text(const char *text, int center_x, int y, int scale, uint32_t color)
{
	int width;
	int height;
	CNFGGetTextExtents(text, &width, &height, scale);
	draw_text(text, center_x - width / 2, y, scale, color);
}

static void draw_circle(int cx, int cy, int radius, uint32_t color)
{
	RDPoint points[32];
	int i;
	for (i = 0; i < 32; i++)
	{
		double angle = (2.0 * PI * i) / 32.0;
		points[i].x = (short)(cx + cos(angle) * radius);
		points[i].y = (short)(cy + sin(angle) * radius);
	}
	CNFGColor(color);
	CNFGTackPoly(points, 32);
}

static void draw_icon(int cx, int cy, int radius, int icon)
{
	CNFGColor(palette[current_track][3]);
	if (icon == 0)
	{
		CNFGTackRectangle(cx - radius / 3, cy - radius / 2,
			cx - radius / 10, cy + radius / 2);
		CNFGTackRectangle(cx + radius / 10, cy - radius / 2,
			cx + radius / 3, cy + radius / 2);
	}
	else if (icon == 1)
	{
		RDPoint triangle[3] = {
			{ (short)(cx - radius / 3), (short)(cy - radius / 2) },
			{ (short)(cx - radius / 3), (short)(cy + radius / 2) },
			{ (short)(cx + radius / 2), (short)(cy) },
		};
		CNFGTackPoly(triangle, 3);
	}
	else if (icon == 2)
	{
		CNFGTackRectangle(cx - radius / 2, cy - radius / 6,
			cx + radius / 2, cy + radius / 6);
		CNFGTackRectangle(cx - radius / 6, cy - radius / 2,
			cx + radius / 6, cy + radius / 2);
	}
	else
	{
		RDPoint triangle[3] = {
			{ (short)(cx + radius / 3), (short)(cy - radius / 2) },
			{ (short)(cx + radius / 3), (short)(cy + radius / 2) },
			{ (short)(cx - radius / 2), (short)(cy) },
		};
		CNFGTackPoly(triangle, 3);
	}
}

static void draw_round_button(int cx, int cy, int radius, uint32_t fill,
	uint32_t outline, int icon)
{
	draw_circle(cx, cy, radius, outline);
	draw_circle(cx, cy, radius - 3, fill);
	draw_icon(cx, cy, radius - 10, icon);
}

static double note_frequency(int step, int track_index)
{
	static const int notes[] = { 0, 3, 7, 10, 12, 7, 3, 5 };
	double semitone = notes[step % 8] + (step / 8) * 12;
	return tracks[track_index].root * pow(2.0, semitone / 12.0);
}

static void audio_callback(struct CNFADriver *driver, short *out, short *in,
	int frames_playback, int frames_record)
{
	int i;
	int channels = driver->channelsPlay;
	int track_index;
	double beat;
	double step_length;
	(void)in;
	(void)frames_record;

	OGLockMutex(state_mutex);
	track_index = current_track;
	beat = 60.0 / tracks[track_index].bpm;
	step_length = beat / 2.0;

	for (i = 0; i < frames_playback; i++)
	{
		double sample = 0;
		double time = song_position;
		int step = (int)(time / step_length);
		double local = fmod(time, step_length) / step_length;
		double envelope = exp(-4.2 * local);
		double frequency = note_frequency(step, track_index);
		double bass_frequency = tracks[track_index].root / 2.0;

		if (is_playing && !audio_suspended)
		{
			audio_phase += 2.0 * PI * frequency / driver->spsPlay;
			bass_phase += 2.0 * PI * bass_frequency / driver->spsPlay;
			if (audio_phase > 2.0 * PI) audio_phase -= 2.0 * PI;
			if (bass_phase > 2.0 * PI) bass_phase -= 2.0 * PI;

			sample = sin(audio_phase) * 0.13 * envelope;
			sample += sin(bass_phase) * 0.11 * (0.55 + 0.45 * cos(PI * local));
			sample += sin(audio_phase * 2.0) * 0.025 * envelope;
			sample += (noise_seed - 0.5) * 0.018;
			noise_seed = fmod(noise_seed * 12.9898 + 0.0017, 1.0);
			sample = clampd(sample, -0.72, 0.72);
			song_position += 1.0 / driver->spsPlay;
			if (song_position >= TRACK_LENGTH) song_position = 0;
		}

		int channel;
		for (channel = 0; channel < channels; channel++)
			*out++ = (short)(sample * 32767.0);
	}

	OGUnlockMutex(state_mutex);
}

static void start_audio(void)
{
	if (audio_driver) return;
	state_mutex = OGCreateMutex();
	if (!state_mutex)
	{
		__android_log_print(ANDROID_LOG_ERROR, "Sonora",
			"Could not create playback state mutex");
		return;
	}
	audio_driver = CNFAInit(0, "Sonora", audio_callback, SAMPLE_RATE,
		SAMPLE_RATE, 2, 0, 1024, 0, 0, 0);
	if (!audio_driver)
	{
		__android_log_print(ANDROID_LOG_ERROR, "Sonora", "Could not start audio");
		OGDeleteMutex(state_mutex);
		state_mutex = 0;
	}
}

static void stop_audio(void)
{
	if (!audio_driver) return;
	CNFAClose(audio_driver);
	audio_driver = 0;
	OGDeleteMutex(state_mutex);
	state_mutex = 0;
}

static void select_track(int next_track)
{
	OGLockMutex(state_mutex);
	current_track = (next_track + TRACK_COUNT) % TRACK_COUNT;
	song_position = 0;
	audio_phase = 0;
	bass_phase = 0;
	OGUnlockMutex(state_mutex);
}

static double get_song_position(void)
{
	double position;
	OGLockMutex(state_mutex);
	position = song_position;
	OGUnlockMutex(state_mutex);
	return position;
}

static int get_current_track(void)
{
	int track_index;
	OGLockMutex(state_mutex);
	track_index = current_track;
	OGUnlockMutex(state_mutex);
	return track_index;
}

static void draw_progress(int left, int right, int y, double position)
{
	int width = right - left;
	int knob_x = left + (int)(width * position / TRACK_LENGTH);
	int minutes = (int)position / 60;
	int seconds = (int)position % 60;
	int total_minutes = TRACK_LENGTH / 60;
	int total_seconds = TRACK_LENGTH % 60;
	char elapsed[12];
	char remaining[12];

	snprintf(elapsed, sizeof(elapsed), "%d:%02d", minutes, seconds);
	snprintf(remaining, sizeof(remaining), "%d:%02d", total_minutes, total_seconds);

	CNFGColor(alpha_color(palette[current_track][4], 70));
	CNFGTackRectangle(left, y, right, y + 5);
	CNFGColor(palette[current_track][3]);
	CNFGTackRectangle(left, y, knob_x, y + 5);
	draw_circle(knob_x, y + 2, 11, palette[current_track][3]);
	draw_text(elapsed, left, y + 28, 3, alpha_color(palette[current_track][4], 190));
	draw_text(remaining, right - 76, y + 28, 3,
		alpha_color(palette[current_track][4], 190));
}

static void draw_waveform(int left, int top, int right, int bottom,
	double position)
{
	int i;
	int center = (top + bottom) / 2;
	int width = right - left;
	for (i = 0; i < 56; i++)
	{
		double phase = i * 0.57 + frame_time * 2.2;
		double envelope = 0.35 + 0.65 * sin(i * 0.19 + frame_time);
		int height = (int)(10 + 38 * (0.25 + 0.75 * fabs(sin(phase))) * envelope);
		int x = left + (i * width) / 55;
		uint32_t color = (i * 55 < (int)(position / TRACK_LENGTH * 55))
			? palette[current_track][3]
			: alpha_color(palette[current_track][4], 65);
		CNFGColor(color);
		CNFGTackRectangle(x - 2, center - height, x + 2, center + height);
	}
}

static void draw_album_art(int cx, int cy, int radius)
{
	int i;
	draw_circle(cx, cy, radius, palette[current_track][1]);
	draw_circle(cx, cy, radius - 18, alpha_color(palette[current_track][2], 210));
	draw_circle(cx, cy, radius - 52, palette[current_track][1]);

	for (i = 0; i < 3; i++)
	{
		int ring = radius - 88 - i * 28;
		if (ring <= 0) break;
		CNFGColor(alpha_color(palette[current_track][4], 46));
		CNFGTackSegment(cx - ring, cy, cx + ring, cy);
		CNFGTackSegment(cx, cy - ring, cx, cy + ring);
	}

	draw_circle(cx, cy, 24, palette[current_track][3]);
	draw_circle(cx, cy, 10, palette[current_track][1]);
}

static void draw_ui(void)
{
	int margin = screen_width < 700 ? 48 : 90;
	int art_radius = clampi(screen_width / 3, 150, 320);
	int art_y = clampi(screen_height / 3, 330, 560);
	int controls_y = clampi(screen_height - 330, 1000, 1740);
	int control_radius = clampi(screen_width / 11, 64, 105);
	int play_radius = control_radius + 25;
	int progress_y = controls_y - 145;
	int title_y = art_y + art_radius + 90;
	int status_y = title_y + 76;
	int button_gap = clampi(screen_width / 4, 185, 315);
	int text_scale = screen_width < 700 ? 5 : 7;
	char now_playing[40];
	char track_number[24];
	double position = get_song_position();
	int playing;

	OGLockMutex(state_mutex);
	playing = is_playing;
	OGUnlockMutex(state_mutex);

	CNFGClearFrame();
	CNFGBGColor = palette[current_track][0];
	CNFGColor(palette[current_track][0]);
	CNFGTackRectangle(0, 0, screen_width, screen_height);

	CNFGColor(alpha_color(palette[current_track][2], 24));
	draw_circle(screen_width / 2, art_y - 40, art_radius + 85,
		alpha_color(palette[current_track][2], 24));

	snprintf(now_playing, sizeof(now_playing), "NOW PLAYING");
	snprintf(track_number, sizeof(track_number), "%02d / %02d",
		current_track + 1, TRACK_COUNT);
	draw_text(now_playing, margin, 76, 4, alpha_color(palette[current_track][4], 180));
	draw_text(track_number, screen_width - margin - 105, 76, 4,
		alpha_color(palette[current_track][4], 180));

	draw_album_art(screen_width / 2, art_y, art_radius);
	draw_centered_text(tracks[current_track].title, screen_width / 2,
		title_y, text_scale, palette[current_track][3]);
	draw_centered_text(tracks[current_track].artist, screen_width / 2,
		status_y, 4, alpha_color(palette[current_track][4], 185));

	draw_waveform(margin, status_y + 78, screen_width - margin,
		status_y + 160, position);
	draw_progress(margin, screen_width - margin, progress_y, position);

	draw_round_button(screen_width / 2 - button_gap, controls_y,
		control_radius, palette[current_track][1],
		alpha_color(palette[current_track][4], 35), 3);
	draw_round_button(screen_width / 2, controls_y, play_radius,
		palette[current_track][2], palette[current_track][2],
		playing ? 0 : 1);
	draw_round_button(screen_width / 2 + button_gap, controls_y,
		control_radius, palette[current_track][1],
		alpha_color(palette[current_track][4], 35), 1);

	draw_centered_text("TAP THE ARTWORK TO PAUSE", screen_width / 2,
		screen_height - 120, 3, alpha_color(palette[current_track][4], 120));
	CNFGFlushRender();
	CNFGSwapBuffers();
}

static void handle_play_pause(void)
{
	OGLockMutex(state_mutex);
	is_playing = !is_playing;
	OGUnlockMutex(state_mutex);
}

static void handle_seek(int x)
{
	int margin = screen_width < 700 ? 48 : 90;
	int position = clampi(x - margin, 0, screen_width - margin * 2);
	OGLockMutex(state_mutex);
	song_position = (double)position / (screen_width - margin * 2) * TRACK_LENGTH;
	audio_phase = 0;
	bass_phase = 0;
	OGUnlockMutex(state_mutex);
}

void HandleKey(int keycode, int down)
{
	if (!down) return;
	if (keycode == 4) AndroidSendToBack(1);
	if (keycode == 66) handle_play_pause();
}

void HandleButton(int x, int y, int button, int down)
{
	int art_radius = clampi(screen_width / 3, 150, 320);
	int art_y = clampi(screen_height / 3, 330, 560);
	int controls_y = clampi(screen_height - 330, 1000, 1740);
	int control_radius = clampi(screen_width / 11, 64, 105);
	int play_radius = control_radius + 25;
	int button_gap = clampi(screen_width / 4, 185, 315);
	int progress_y = controls_y - 145;
	int margin = screen_width < 700 ? 48 : 90;

	if (down)
	{
		touch_down = 1;
		touch_x = x;
		touch_y = y;
	}
	else if (touch_down)
	{
		touch_down = 0;
		if (in_rect(x, y, margin, progress_y - 20,
			screen_width - margin, progress_y + 70))
		{
			handle_seek(x);
		}
		else if ((x - screen_width / 2) * (x - screen_width / 2) +
			(y - art_y) * (y - art_y) < art_radius * art_radius)
		{
			handle_play_pause();
		}
		else if (in_rect(x, y, screen_width / 2 - button_gap - control_radius,
			controls_y - control_radius,
			screen_width / 2 - button_gap + control_radius,
			controls_y + control_radius))
		{
			select_track(get_current_track() - 1);
		}
		else if (in_rect(x, y, screen_width / 2 - play_radius,
			controls_y - play_radius,
			screen_width / 2 + play_radius,
			controls_y + play_radius))
		{
			handle_play_pause();
		}
		else if (in_rect(x, y, screen_width / 2 + button_gap - control_radius,
			controls_y - control_radius,
			screen_width / 2 + button_gap + control_radius,
			controls_y + control_radius))
		{
			select_track(get_current_track() + 1);
		}
	}
	(void)button;
}

void HandleMotion(int x, int y, int mask)
{
	if (touch_down)
	{
		touch_x = x;
		touch_y = y;
	}
	(void)mask;
}

int HandleDestroy(void)
{
	stop_audio();
	return 0;
}

void HandleSuspend(void)
{
	OGLockMutex(state_mutex);
	audio_suspended = 1;
	OGUnlockMutex(state_mutex);
}

void HandleResume(void)
{
	OGLockMutex(state_mutex);
	audio_suspended = 0;
	OGUnlockMutex(state_mutex);
}

int main(void)
{
	CNFGSetupFullscreen("Sonora", 0);
	CNFGGetDimensions(&screen_width, &screen_height);
	start_audio();
	last_frame_time = OGGetAbsoluteTime();

	while (1)
	{
		CNFGHandleInput();
		frame_time = OGGetAbsoluteTime();
		if (frame_time - last_frame_time > 0.016)
		{
			last_frame_time = frame_time;
			draw_ui();
		}
		else
		{
			usleep(8000);
		}
	}

	return 0;
}
