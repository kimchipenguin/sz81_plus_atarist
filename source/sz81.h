/* sz81 Copyright (C) 2007-2011 Thunor <thunorsif@hotmail.com>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */

/* sz81.h - the settings and state shared by the emulator (common.c,
 * sound.c, z80.c, loadp.c, emu_*.c, loadsave.c) and the Atari front end.
 * Made from what was left of sz81's sdl.h, sdl_engine.h and sdl_*.h. */

#ifndef SZ81_H
#define SZ81_H

#include <sys/stat.h>
#include <ctype.h>
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "keys.h"

#define TRUE 1
#define FALSE 0
#define REPEAT 2
#define UNDEFINED -1

#define MAX_KEYCODES 358	/* the PC key codes stop at 322, then sz81's own */

/* Interrupt types */
#define INTERRUPT_EMULATOR_RESET 3
#define INTERRUPT_EMULATOR_EXIT 4

/* Machine models */
#define MODEL_ZX81 0
#define MODEL_ZX80 1
#define MODEL_ZX80_8K 2

/* Load file methods */
#define LOAD_FILE_METHOD_NONE 0
#define LOAD_FILE_METHOD_DETECT 1
#define LOAD_FILE_METHOD_AUTOLOAD 2
#define LOAD_FILE_METHOD_FORCEDLOAD 3
#define LOAD_FILE_METHOD_NAMEDLOAD 4
#define LOAD_FILE_METHOD_SELECTLOAD 5
#define LOAD_FILE_METHOD_SELECTLOADOK 6
#define LOAD_FILE_METHOD_STATELOAD 7

/* Save file methods */
#define SAVE_FILE_METHOD_NAMEDSAVE 1
#define SAVE_FILE_METHOD_UNNAMEDSAVE 2
#define SAVE_FILE_METHOD_STATESAVE 3

/* Sound devices */
#define DEVICE_NONE 0
#define DEVICE_QUICKSILVA 1
#define DEVICE_ZONX 2
#define DEVICE_VSYNC 3

#define SOUND_BUFFER_SIZE (1024 * 16)

#define MAX_FRAMESKIP 9

/* Components: what has the keyboard (only COMP_EMU on the Atari) */
#define COMP_EMU 1
#define COMP_LOAD 2
#define COMP_VKEYB 4
#define COMP_CTB 8
#define COMP_RUNOPTS0 16
#define COMP_RUNOPTS1 32
#define COMP_RUNOPTS2 64
#define COMP_RUNOPTS3 128
#define COMP_RUNOPTS_ALL (COMP_RUNOPTS0 | COMP_RUNOPTS1 | COMP_RUNOPTS2 | COMP_RUNOPTS3)
#define COMP_LDFILE 256
#define COMP_SSTATE 512
#define COMP_DIALOG 1024
#define COMP_ALL ((COMP_DIALOG - 1) | COMP_DIALOG)

/* Control remapping */
#define MAX_CTRL_REMAPS 64

/* Cursor (virtual) device control IDs */
#define CURSOR_REMAP 32762
#define CURSOR_N 32763
#define CURSOR_S 32764
#define CURSOR_W 32765
#define CURSOR_E 32766
#define CURSOR_HIT 32767

#define DEVICE_KEYBOARD 1
#define DEVICE_JOYSTICK 2
#define DEVICE_CURSOR 3

#define KEY_REPEAT_DELAY 320		/* Default granularity of 40ms */
#define KEY_REPEAT_INTERVAL 120		/* Default granularity of 40ms */

#define JOYSTICK_DEAD_ZONE 75

/* Key repeat manager function IDs */
#define KRM_FUNC_RELEASE 0
#define KRM_FUNC_REPEAT 1
#define KRM_FUNC_TICK 2

/* Local resources */
#define LOCAL_DATA_DIR "local"
#define RESOURCE_FILE "sz81rc"		/* TOS file names are 8.3 */
#define LOCAL_PRTOUT_DIR "prtout"
#define LOCAL_SAVSTA_DIR "savsta"
#define LOCAL_SCNSHT_DIR "scnsht"
#define LOCAL_PROGRM_DIR "progrm"

#define IMG_WM_ICON "sz81.bmp"
#define IMG_ICONS "sz81icons.bmp"

#define ROM_ZX80 "zx80.rom"
#define ROM_ZX81 "zx81.rom"

/* Notification function IDs */
#define NOTIFICATION_SHOW 1
#define NOTIFICATION_KILL 2
#define NOTIFICATION_ACTIVE 3

/* Notification timeouts in ms */
#define NOTIFICATION_TIMEOUT_1250 1250
#define NOTIFICATION_TIMEOUT_750 750

/* Loading and saving */
#define DIR_DELIMITER_CHAR '/'

/* Directory List file types */
#define DIRLIST_FILETYPE_HIDDEN 1
#define DIRLIST_FILETYPE_ZX80 2
#define DIRLIST_FILETYPE_ZX81 4
#define DIRLIST_FILETYPE_TXT 8

/* Save state dialog operating modes */
#define SSTATE_MODE_SAVE 0
#define SSTATE_MODE_LOAD 1

/* Variables */
int keyboard_buffer[MAX_KEYCODES];

struct {
	int fullscreen;
	int scale;
	int xres;
	int yres;
	char filename[256];
} com_line;

struct {
	int state;		/* FALSE=video output/keyboard input disabled, TRUE=all active */
	int paused;		/* Via Pause key: TRUE=emulation on-hold, keyboard input disabled */
	int m1not;
	int wrx;
	int chrgen;
	int speed;		/* 10ms=200%, 20ms=100%, 30ms=66%, 40ms=50% */
	int frameskip;	/* 0 to MAX_FRAMESKIP */
	int *model;		/* Points to z81's zx80: 0=ZX81, 1=ZX80 */
	int ramsize;	/* 1, 2, 3, 4, 16, 32, 48 or 56K */
	int invert;
	int autoload;	/* Set to TRUE when auto-loading or forced-loading */
} emulator;

struct {
	int state;
	int volume;
	int device;		/* DEVICE_* */
	int stereo;
	uint8_t buffer[SOUND_BUFFER_SIZE];
	int buffer_start;
	int buffer_end;
} audio;

struct {
	int state;
	unsigned char data[4 * 1024];
} zx80rom;

struct {
	int state;
	unsigned char data[8 * 1024];
} zx81rom;

struct keyrepeat {
	int delay;
	int interval;
};
struct keyrepeat key_repeat;

struct {
	int fullscreen;
	int scale;			/* 1, 2 or 3 */
	int xres;
	int yres;
	int redraw;			/* TRUE to redraw entire screen */
} video;

/* Kept for the settings file */
struct {
	int alpha;
	int autohide;		/* TRUE to hide on newline */
	int toggle_shift;	/* TRUE for toggle, FALSE for sticky */
} vkeyb;

struct colourtable {
	uint32_t colour_key;
	uint32_t bmf_fg_default;
	uint32_t emu_fg;
	uint32_t emu_bg;
	uint32_t hs_load_selected;
	uint32_t hs_load_pressed;
	uint32_t hs_vkeyb_zx80_selected;
	uint32_t hs_vkeyb_zx80_pressed;
	uint32_t hs_vkeyb_zx80_toggle_pressed;
	uint32_t hs_vkeyb_zx81_selected;
	uint32_t hs_vkeyb_zx81_pressed;
	uint32_t hs_vkeyb_zx81_toggle_pressed;
	uint32_t hs_ctb_selected;
	uint32_t hs_ctb_pressed;
	uint32_t hs_options_selected;
	uint32_t hs_options_pressed;
};
struct colourtable colours;

struct Notification {
	char title[31];		/* The title bar text */
	char text[31];		/* A single line message */
	int timeout;		/* In ms */
};

struct {
	char filename[256];
	int rewrite;
} rcfile;

int joystick_dead_zone;
int show_input_id;

struct ctrlremap {
	int components;		/* An OR'd combination of COMP_ IDs */
	int protected;		/* TRUE to prevent this from being runtime modified */
	int device;			/* The source device e.g. DEVICE_JOYSTICK */
	int id;				/* The source control id */
	int remap_device;	/* The destination device e.g. DEVICE_KEYBOARD */
	int remap_id;		/* The main destination control id */
	int remap_mod_id;	/* An additional modifier destination control id */
};
struct ctrlremap ctrl_remaps[MAX_CTRL_REMAPS];

struct {
	int state;
	char dir[256];			/* The directory that files are loaded from and saved to */
	char *dirlist;			/* A list containing compatible entries from the directory */
	int dirlist_sizeof;		/* The size of each element within the list */
	int dirlist_count;		/* The count of files within the list */
	int dirlist_top;		/* The GUI list top as an index into the list */
	int dirlist_selected;	/* The selected item as an index into the list */
	char loaded[256];		/* The fullpath of the most recently loaded/saved file */
	int method;				/* The loading method to be implemented for certain methods */
} load_file_dialog;

struct {
	int slots[9];		/* The slots currently saved to (existing state files) */
} save_state_dialog;

char startdir[256];

extern int signal_int_flag;
extern char *zxpfilename;
extern int load_selector_state;
extern int emulator_ramsize;
extern int emulator_model;

/* The emulator */
extern void initmem(void);
extern void frame_pause(void);
extern void do_interrupt(void);
int cvtChroma(unsigned char c);

/* emu_*.c */
int com_line_process(int argc, char *argv[]);
void rcfile_read(void);
void rcfile_write(void);
void local_data_dir_init(void);
int zxroms_init(void);
void zxprinter_init(void);
int get_active_component(void);
void emulator_reset(void);
int emulator_hold(int *condition);
void emulator_exit(void);
void toggle_emulator_paused(int force);
void key_repeat_manager(int funcid, InputEvent *event, int eventid);
void keyboard_buffer_reset(int shift_reset, int exclude1, int exclude2);
int keysym_to_keycode(char *keysym);
char *keycode_to_keysym(int keycode);

/* loadsave.c */
int filetype_casecmp(char *filename, char *filetype);
int load_file(int parameter, int method);
int save_file(int parameter, int method);
void load_file_dialog_dirlist_populate(int refresh);
int save_state_dialog_slots_populate(void);
void strcatdelimiter(char *toappendto);
char *file_dialog_basename(char *dir);
void file_dialog_cd(char *dir, char *direntry);
void dirlist_populate(char *dir, char **dirlist, int *dirlist_sizeof,
	int *dirlist_count, int filetypes);
int get_filename_next_highest(char *dir, char *format);

/* The front end (native.c, atari.c) */
int video_setmode(void);
int keyboard_update(void);
int notification_show(int funcid, struct Notification *notification);
void save_screenshot(void);
void toggle_ldfile_state(void);
void toggle_sstate_state(int mode);
int runopts_is_a_reset_scheduled(void);
/* The sound device: audio_init() returns FALSE on success; audio_frame()
 * (emu_sound.c) takes the samples of a frame */
int audio_init(int freq, int *stereo, int *sixteenbit);
void audio_frame(unsigned char *data, int len);
void audio_end(void);

#include "atari.h"
#include "common.h"
#include "sound.h"
#include "z80.h"

#endif
