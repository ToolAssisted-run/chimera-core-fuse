/* cinterface.c - Fuse behind Chimera's guest interface.
 *
 * Fuse is a desktop program: a main() that reads a command line and a
 * settings file, opens a window and runs until told to stop. Here it is
 * switched on by one call (fuse_chimera_init, the only patch) with the
 * frontend's settings written as the command line Fuse already
 * understands, and then run one television frame at a time. Its window is
 * the "null" one with a display that keeps the picture (chimera_ui.c), its
 * sound card keeps the sound (chimera_sound.c), and its platform layer
 * knows no home folder, no clock and no network (chimera_compat.c).
 *
 * This file compiles IDENTICALLY for the guest (miniBox's emulibc) and for the
 * native reference build (native-shim/emulibc.h): the tests compare the two.
 */
#include "config.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <emulibc.h>
#include <waterbox_settings.h>
#include <waterbox_slots.h>

#include "debugger/debugger.h"
#include "event.h"
#include "fuse.h"
#include "keyboard.h"
#include "machine.h"
#include "memory_pages.h"
#include "peripherals/joystick.h"
#include "settings.h"
#include "snapshot.h"
#include "spectrum.h"
#include "tape.h"
#include "z80/z80.h"

#include "chimera_glue.h"
#include "chimera_roms.h"

int fuse_chimera_init(int argc, char **argv);

/* ---- the wire: waterbox.config "input.buttons" order -----------------------
 * The forty keys of a Spectrum's keyboard, row by row as they are printed;
 * then the tape's Play and Stop, and Reset; then two joysticks of four
 * directions and a fire button. */
static const keyboard_key_name kKeys[] = {
	KEYBOARD_1, KEYBOARD_2, KEYBOARD_3, KEYBOARD_4, KEYBOARD_5, KEYBOARD_6, KEYBOARD_7, KEYBOARD_8, KEYBOARD_9, KEYBOARD_0,
	KEYBOARD_q, KEYBOARD_w, KEYBOARD_e, KEYBOARD_r, KEYBOARD_t, KEYBOARD_y, KEYBOARD_u, KEYBOARD_i, KEYBOARD_o, KEYBOARD_p,
	KEYBOARD_a, KEYBOARD_s, KEYBOARD_d, KEYBOARD_f, KEYBOARD_g, KEYBOARD_h, KEYBOARD_j, KEYBOARD_k, KEYBOARD_l, KEYBOARD_Enter,
	KEYBOARD_Caps, KEYBOARD_z, KEYBOARD_x, KEYBOARD_c, KEYBOARD_v, KEYBOARD_b, KEYBOARD_n, KEYBOARD_m, KEYBOARD_Symbol, KEYBOARD_space,
};
enum {
	KEY_COUNT = 40,
	BTN_TAPE_PLAY = KEY_COUNT,
	BTN_TAPE_STOP,
	BTN_RESET,
	BTN_JOY1, /* Up, Down, Left, Right, Fire */
	BTN_JOY2 = BTN_JOY1 + 5,
	BTN_COUNT = BTN_JOY2 + 5,
};
static const joystick_button kJoy[5] = {
	JOYSTICK_BUTTON_UP, JOYSTICK_BUTTON_DOWN, JOYSTICK_BUTTON_LEFT, JOYSTICK_BUTTON_RIGHT, JOYSTICK_BUTTON_FIRE,
};

/* A text a person reads is a key of languages/en.json, each of its
 * arguments after a TEXT_ARG (chimera docs/translations.md). TEXT_ARG is a
 * string of its own so the byte after it is never read as more of its hex. */
#define TEXT_ARG "\x1f"

static char g_loadError[640];
static int g_inited;
static int g_inputRead;
static uint8_t g_setButtons[BTN_COUNT];
static uint8_t g_held[BTN_COUNT];
static uint64_t g_frames;
static int g_vsyncNum = 50, g_vsyncDen = 1;

/* Fuse reads the keyboard through this one function; the build wraps it
 * (-Wl,--wrap) so that a frame in which the program looked at the keys is
 * known from one in which it did not. */
libspectrum_byte __real_keyboard_read(libspectrum_byte porth);
libspectrum_byte __wrap_keyboard_read(libspectrum_byte porth)
{
	g_inputRead = 1;
	return __real_keyboard_read(porth);
}

/* Fuse uses the C library's rand() in two places (a disc drive's speed and
 * a microdrive cartridge's length) and seeds it from the clock. The C
 * library's generator is another one in another C library, and the clock is
 * nobody's business: the build names these two instead. */
static uint32_t g_rand = 1;
int chimera_rand(void)
{
	g_rand = g_rand * 1103515245u + 12345u;
	return (int)((g_rand >> 16) & 0x7fff);
}
void chimera_srand(unsigned seed) { (void)seed; }

/* A setting's value from the settings the frontend mounted, or the default. */
static const char *setting(const char *name, const char *fallback, char *out, int size)
{
	snprintf(out, size, "%s", fallback);
	wbx_setting_str(name, out, size);
	return out;
}
static int on(const char *name, int fallback)
{
	char v[16];
	setting(name, fallback ? "true" : "false", v, sizeof v);
	return !strcmp(v, "true") || !strcmp(v, "1");
}
static int one_of(const char *value, const char *const *list)
{
	for (int i = 0; list[i]; i++)
		if (!strcmp(value, list[i])) return i;
	return -1;
}

/* the machines, by Fuse's own names for them (machine.c) */
static const char *const kMachines[] = {
	"16", "48", "48_ntsc", "128", "plus2", "plus2a", "plus3", "plus3e", "se", "2048", "2068", "ts2068",
	"pentagon", "pentagon512", "pentagon1024", "scorpion", NULL,
};
/* a joystick socket's kinds, in the order of Fuse's joystick_type_t */
static const char *const kJoysticks[] = {
	"none", "cursor", "kempston", "sinclair1", "sinclair2", "timex1", "timex2", "fuller", NULL,
};

ECL_EXPORT const char *GetLoadError(void) { return g_loadError; }

ECL_EXPORT int Init(void)
{
	g_loadError[0] = '\0';

	/* The program: the project slot's file, else the file the frontend
	 * opened on its own, whose name it mounts beside it. Fuse tells what a
	 * file is (a tape, a snapshot, a disc) from its contents and its name. */
	static char file[512];
	char name[512] = "";
	file[0] = '\0';
	if (wbx_slot_count("media") > 0 && wbx_slot_name("media", 0, name, sizeof name) != NULL) {
		snprintf(file, sizeof file, "%s", name);
	} else {
		FILE *f = fopen("rom.name", "rb");
		if (f) {
			size_t n = fread(file, 1, sizeof file - 1, f);
			fclose(f);
			file[n] = '\0';
			while (n > 0 && (file[n - 1] == '\n' || file[n - 1] == '\r')) file[--n] = '\0';
		}
	}

	static char machine[32], joy1[16], joy2[16], joyArg1[8], joyArg2[8], loading[16];
	setting("machine", "48", machine, sizeof machine);
	if (one_of(machine, kMachines) < 0) {
		snprintf(g_loadError, sizeof g_loadError, "error.bad_machine" TEXT_ARG "%s", machine);
		return 0;
	}
	const int j1 = one_of(setting("joystick_1", "kempston", joy1, sizeof joy1), kJoysticks);
	const int j2 = one_of(setting("joystick_2", "none", joy2, sizeof joy2), kJoysticks);
	if (j1 < 0 || j2 < 0) {
		snprintf(g_loadError, sizeof g_loadError, "error.bad_joystick" TEXT_ARG "%s", j1 < 0 ? joy1 : joy2);
		return 0;
	}
	snprintf(joyArg1, sizeof joyArg1, "%d", j1);
	snprintf(joyArg2, sizeof joyArg2, "%d", j2);
	setting("tape_loading", "fast", loading, sizeof loading);
	if (strcmp(loading, "fast") && strcmp(loading, "real")) {
		snprintf(g_loadError, sizeof g_loadError, "error.bad_loading" TEXT_ARG "%s", loading);
		return 0;
	}
	const int fast = !strcmp(loading, "fast");

	/* The settings, as Fuse's command line. What is not said here is Fuse's
	 * own default. Said because a core must:
	 *  --no-fastload         Fuse's "fastload" is not a faster tape, it is
	 *                        the emulator running flat out with the sound
	 *                        off while a tape plays: pacing is the
	 *                        frontend's, and the sound stays on;
	 *  --no-confirm-actions, --no-statusbar, --no-autosave-settings
	 *                        nobody is there to answer, to look, or to have
	 *                        a settings file written for. */
	static char *argv[40];
	int argc = 0;
	argv[argc++] = (char *)"fuse";
	argv[argc++] = (char *)"--machine";
	argv[argc++] = machine;
	argv[argc++] = (char *)"--joystick-1-output";
	argv[argc++] = joyArg1;
	argv[argc++] = (char *)"--joystick-2-output";
	argv[argc++] = joyArg2;
	/* A Kempston joystick needs its interface plugged in, and a Fuller one
	 * the Fuller box: in Fuse those are switches of their own. The Sinclair
	 * sockets are the Interface 2's, which Fuse has plugged in by itself. */
	const int kempston = j1 == 2 || j2 == 2, fuller = j1 == 7 || j2 == 7;
	argv[argc++] = (char *)(kempston ? "--kempston" : "--no-kempston");
	argv[argc++] = (char *)(fuller ? "--fuller" : "--no-fuller");
	/* a tape's fast ways in: the ROM's loading routine answered at once
	 * (traps), and a game's own loader run without waiting for the tape
	 * (accelerate). "real" plays the tape as a tape recorder would. */
	argv[argc++] = (char *)(fast ? "--traps" : "--no-traps");
	argv[argc++] = (char *)(fast ? "--accelerate-loader" : "--no-accelerate-loader");
	argv[argc++] = (char *)(on("auto_load", 1) ? "--auto-load" : "--no-auto-load");
	/* Fuse watches for a program reading the tape and starts the tape for
	 * it, and stops it when the reading ends. With that off the tape is the
	 * buttons Tape Play and Tape Stop's alone. */
	argv[argc++] = (char *)(on("tape_auto", 1) ? "--detect-loader" : "--no-detect-loader");
	argv[argc++] = (char *)(on("issue2", 0) ? "--issue2" : "--no-issue2");
	argv[argc++] = (char *)(on("late_timings", 0) ? "--late-timings" : "--no-late-timings");
	argv[argc++] = (char *)"--no-fastload";
	argv[argc++] = (char *)"--no-confirm-actions";
	argv[argc++] = (char *)"--no-statusbar";
	argv[argc++] = (char *)"--no-autosave-settings";
	if (file[0]) argv[argc++] = file;
	argv[argc] = NULL;

	/* the machines' ROMs that are built in, before Fuse looks for any */
	chimera_roms_install();

	chimera_last_error[0] = '\0';
	if (fuse_chimera_init(argc, argv)) {
		snprintf(g_loadError, sizeof g_loadError, "error.not_started" TEXT_ARG "%s",
			chimera_last_error[0] ? chimera_last_error : "error.no_reason");
		return 0;
	}
	if (chimera_last_error[0] && file[0]) {
		/* Fuse starts the machine even when the file could not be used */
		snprintf(g_loadError, sizeof g_loadError, "%s", chimera_last_error);
		return 0;
	}

	/* the frame rate is the machine's: its processor's speed over the
	 * T-states of one television frame (50.08 for a 48K Spectrum) */
	g_vsyncNum = machine_current->timings.processor_speed;
	g_vsyncDen = machine_current->timings.tstates_per_frame;
	g_inited = 1;
	return 1;
}

ECL_EXPORT void SetButton(int32_t index, int32_t state)
{
	if (index >= 0 && index < BTN_COUNT) g_setButtons[index] = state ? 1 : 0;
}

ECL_EXPORT void SetAxis(int32_t index, int32_t value) { (void)index; (void)value; }

ECL_EXPORT void FrameAdvance(uint64_t packed)
{
	uint8_t now[BTN_COUNT];
	for (int i = 0; i < BTN_COUNT; i++)
		now[i] = g_setButtons[i] | (uint8_t)((packed >> i) & 1);

	if (now[BTN_RESET] && !g_held[BTN_RESET]) machine_reset(0);
	if (now[BTN_TAPE_PLAY] && !g_held[BTN_TAPE_PLAY]) tape_do_play(0);
	if (now[BTN_TAPE_STOP] && !g_held[BTN_TAPE_STOP]) tape_stop();
	for (int i = 0; i < KEY_COUNT; i++) {
		if (now[i] == g_held[i]) continue;
		if (now[i]) keyboard_press(kKeys[i]);
		else keyboard_release(kKeys[i]);
	}
	for (int j = 0; j < 2; j++) {
		for (int b = 0; b < 5; b++) {
			const int i = (j ? BTN_JOY2 : BTN_JOY1) + b;
			if (now[i] != g_held[i]) joystick_press(j, kJoy[b], now[i]);
		}
	}
	memcpy(g_held, now, sizeof g_held);

	g_inputRead = 0;
	chimera_audio_pairs = 0;
	chimera_frame_done = 0;
	/* Fuse's own loop (fuse.c main), until its display says a frame is done */
	while (!chimera_frame_done && !fuse_exiting) {
		z80_do_opcodes();
		event_do_events();
	}
	g_frames++;
	chimera_machine_seconds = (double)g_frames * g_vsyncDen / g_vsyncNum;
}

ECL_EXPORT uint32_t *GetVideoBgra(void) { return chimera_video; }
ECL_EXPORT int GetVideoWidth(void) { return chimera_video_w; }
ECL_EXPORT int GetVideoHeight(void) { return chimera_video_h; }

ECL_EXPORT int16_t *GetAudio(void) { return chimera_audio; }
ECL_EXPORT int GetAudioSampleCount(void) { return chimera_audio_pairs; }

ECL_EXPORT int GetVsyncNumerator(void) { return g_vsyncNum; }
ECL_EXPORT int GetVsyncDenominator(void) { return g_vsyncDen; }

ECL_EXPORT int InputWasRead(void) { return g_inputRead; }

/* The machine's memory for RAM tools: every page of RAM Fuse keeps, 16 KiB
 * each, in the order of the page numbers. A 48K Spectrum uses pages 5, 2
 * and 0 (the screen is at the start of page 5); a 128K one uses 0 to 7; the
 * big Pentagon and Scorpion machines use more. Pages a machine does not have
 * stay as they were when it was switched on. */
ECL_EXPORT int GetMemoryDomainCount(void) { return g_inited ? 1 : 0; }
ECL_EXPORT const char *GetMemoryDomainName(int i) { return i == 0 ? "RAM" : ""; }
ECL_EXPORT uint8_t *GetMemoryDomainPtr(int i) { return i == 0 ? &RAM[0][0] : NULL; }
ECL_EXPORT int64_t GetMemoryDomainSize(int i)
{
	return i == 0 && g_inited ? (int64_t)sizeof RAM : 0;
}
ECL_EXPORT int GetMemoryDomainWritable(int i) { return i == 0 ? 1 : 0; }

/* The machine's memory as its processor sees it: 64 KiB, ROM at the bottom,
 * with whichever pages are switched in. This is the map a game's own
 * addresses are in (the screen at 4000, the system variables at 5C00), and
 * what a RAM tool usually wants. A write to ROM changes nothing. */
ECL_EXPORT int32_t GetBusCount(void) { return g_inited ? 1 : 0; }
ECL_EXPORT const char *GetBusName(int32_t i) { return i == 0 ? "System Bus" : ""; }
ECL_EXPORT int64_t GetBusSize(int32_t i) { return i == 0 ? 0x10000 : 0; }
ECL_EXPORT int32_t GetBusWritable(int32_t i) { return i == 0 ? 1 : 0; }
ECL_EXPORT int32_t PeekBus(int32_t bus, int32_t addr)
{
	if (bus != 0 || !g_inited) return 0;
	return readbyte_internal((libspectrum_word)addr);
}
ECL_EXPORT void PokeBus(int32_t bus, int32_t addr, int32_t value)
{
	if (bus != 0 || !g_inited) return;
	writebyte_internal((libspectrum_word)addr, (libspectrum_byte)value);
}
ECL_EXPORT const uint8_t *ReadBus(int32_t bus, int64_t addr, int32_t len)
{
	/* an answer to a tool is in no savestate */
	ECL_INVISIBLE static uint8_t buffer[0x10000];
	if (bus != 0 || !g_inited || len < 0 || len > (int32_t)sizeof buffer) return NULL;
	for (int32_t i = 0; i < len; i++)
		buffer[i] = readbyte_internal((libspectrum_word)(addr + i));
	return buffer;
}

/* ---- Trace and watches: the debugging tools (MCP trace_cpu and
 * trace_memory, the Trace Logger, breakpoints and watchpoints) ----------
 *
 * Fuse is told nothing about these beyond three calls (patch 0003): at
 * each instruction boundary, and at each readbyte/writebyte the processor
 * makes. Everything behind those calls is here, in invisible memory, so
 * no savestate carries it and a load keeps the watches and the tracing
 * wish, as the engine promises. The buffer and the table are invisible
 * for the same reason the callback address is: whichever session asks,
 * the machine is the machine either way.
 *
 * One scope: the System Bus, the 64 KiB the processor sees, the same
 * addresses its bus above uses. An opcode fetch is not a read (Fuse
 * fetches it through readbyte_internal, as it does for its own debugger's
 * read breakpoints); an exec watch is an instruction about to run, at
 * its first byte. A read or write with no instruction of its own (the
 * stack pushes of an interrupt accepted between instructions) is
 * reported with the previous instruction's address, as the Gambatte
 * core's are. A write to ROM the processor attempts is reported like any
 * other; it changes nothing, as it always did. */

/* The trace buffer: NUL-terminated lines the engine drains once a frame.
 * A frame here is at most about 17,500 instructions (69,888 T-states at
 * 4 a NOP) and a line is under 128 bytes, so 8 MiB holds several frames
 * undrained; on overflow lines stop and the flag is left set. */
#define CHIMERA_TRACE_BYTES (8 << 20)
ECL_INVISIBLE static char g_trace[CHIMERA_TRACE_BYTES];
ECL_INVISIBLE static int g_traceUsed, g_traceLines, g_traceOverflow, g_traceEnabled;

/* What is watched: kinds 0 exec, 1 read, 2 write; up to 64 addresses a
 * kind (a full table refuses, it never silently drops a watch), or every
 * address of the bus. */
#define CHIMERA_WATCH_KINDS 3
#define CHIMERA_WATCH_MAX 64
ECL_INVISIBLE static uint64_t g_memCallback;
ECL_INVISIBLE static uint64_t g_memPc;
ECL_INVISIBLE static uint16_t g_watchAddr[CHIMERA_WATCH_KINDS][CHIMERA_WATCH_MAX];
ECL_INVISIBLE static uint8_t g_watchCount[CHIMERA_WATCH_KINDS];
ECL_INVISIBLE static uint8_t g_watchAny[CHIMERA_WATCH_KINDS];

typedef uintptr_t (*chimera_mem_call)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);

static int chimera_watch_present(int kind)
{
	return g_watchAny[kind] || g_watchCount[kind] > 0;
}
static int chimera_watched(int kind, uint64_t address)
{
	if (g_watchAny[kind])
		return 1;
	for (int i = 0; i < g_watchCount[kind]; i++)
		if (g_watchAddr[kind][i] == address)
			return 1;
	return 0;
}
/* One call to whoever watches: kind, scope 0 (the System Bus), the
 * access's address, value and size (1: a byte; an instruction's first
 * byte). For a read or a write the value goes in a slot the caller may
 * rewrite, and what comes back in it is what the processor then reads or
 * writes; the call's own answer says nothing either way (the engine
 * writes a replacement into the slot before returning). */
static uint64_t chimera_mem_hit(int kind, uint64_t address, uint64_t value, int replaceable)
{
	uint64_t now = value;
	if (g_memCallback)
		((chimera_mem_call)g_memCallback)(kind, 0, address, value, 1,
			replaceable ? (uintptr_t)&now : 0);
	return now;
}

static void chimera_trace_clear(void)
{
	g_traceUsed = g_traceLines = g_traceOverflow = 0;
	g_trace[0] = '\0';
}

/* One trace line for the instruction at pc, made before it runs: its
 * address, its bytes and Fuse's own disassembly of it on the left of a
 * tab, the registers on the right. Reading the bytes and disassembling
 * go through readbyte_internal, so making a line touches neither the
 * machine nor its timing. */
static void chimera_trace_line(libspectrum_word pc)
{
	char text[64], ops[32], line[256];
	size_t length = 1;
	int o = 0;
	debugger_disassemble(text, sizeof text, &length, pc);
	if (length < 1)
		length = 1;
	if (length > 8)
		length = 8;
	for (size_t i = 0; i < length; i++)
		o += snprintf(ops + o, sizeof ops - (size_t)o, "%s%02X", i ? " " : "",
			readbyte_internal((libspectrum_word)(pc + i)));
	const int n = snprintf(line, sizeof line,
		"PC:%04X OP:%s %s\tAF:%04X BC:%04X DE:%04X HL:%04X IX:%04X IY:%04X SP:%04X",
		pc, ops, text, z80.af.w, z80.bc.w, z80.de.w, z80.hl.w, z80.ix.w, z80.iy.w, z80.sp.w);
	if (n < 0 || n >= (int)sizeof line)
		return;
	if (g_traceUsed + n + 1 > CHIMERA_TRACE_BYTES) {
		g_traceOverflow = 1;
		return;
	}
	memcpy(g_trace + g_traceUsed, line, (size_t)n);
	g_traceUsed += n;
	g_trace[g_traceUsed++] = '\0';
	g_traceLines++;
}

/* Patch 0003's calls. The wanted checks run per instruction and per
 * access, so they are one plain test each: tracing on, or any watch at
 * all (which is also what keeps g_memPc current for a read or write
 * watch when no exec watch asks). */
int chimera_trace_wanted(void)
{
	return g_traceEnabled || chimera_watch_present(0) || chimera_watch_present(1) || chimera_watch_present(2);
}
void chimera_trace_instruction(libspectrum_word pc)
{
	g_memPc = pc;
	if (chimera_watch_present(0) && chimera_watched(0, pc))
		chimera_mem_hit(0, pc, 0, 0);
	if (g_traceEnabled)
		chimera_trace_line(pc);
}
int chimera_read_watched(void)
{
	return g_memCallback && chimera_watch_present(1);
}
libspectrum_byte chimera_trace_read(libspectrum_word address, libspectrum_byte value)
{
	if (!chimera_watched(1, address))
		return value;
	return (libspectrum_byte)chimera_mem_hit(1, address, value, 1);
}
int chimera_write_watched(void)
{
	return g_memCallback && chimera_watch_present(2);
}
libspectrum_byte chimera_trace_write(libspectrum_word address, libspectrum_byte value)
{
	if (!chimera_watched(2, address))
		return value;
	return (libspectrum_byte)chimera_mem_hit(2, address, value, 1);
}

/* The trace exports: the engine drains the buffer once a frame and
 * tells the core again after every load whether to trace. Turning
 * tracing off clears what is in the buffer, as keeping it would only
 * hand the next drain lines traced before the ask. */
ECL_EXPORT void TraceSetEnabled(int32_t on)
{
	g_traceEnabled = on ? 1 : 0;
	if (!on)
		chimera_trace_clear();
}
ECL_EXPORT int32_t TraceGetLineCount(void) { return g_traceLines; }
ECL_EXPORT int32_t TraceGetUsedBytes(void) { return g_traceUsed; }
ECL_EXPORT const char *TraceGetBuffer(void) { return g_trace; }
ECL_EXPORT void TraceClear(void) { chimera_trace_clear(); }
ECL_EXPORT int32_t TraceGetOverflow(void) { return g_traceOverflow; }
ECL_EXPORT const char *TraceGetHeader(void)
{
	return "Z80: PC, opcode bytes, instruction | AF, BC, DE, HL, IX, IY, SP";
}

/* The memory callback exports. The scopes are asked before Init, so
 * they are a constant; SetMemoryCallback likewise lands before Init and
 * is only stored. A watch is on a bus address (0 to FFFF) or every
 * address (UINT64_MAX); there is one scope, 0. */
ECL_EXPORT const char *GetMemoryCallbackScopes(void) { return "System Bus"; }
ECL_EXPORT void SetMemoryCallback(uint64_t fn) { g_memCallback = fn; }
ECL_EXPORT int32_t AddMemoryWatch(int32_t kind, int32_t scope, uint64_t address)
{
	if (kind < 0 || kind >= CHIMERA_WATCH_KINDS || scope != 0)
		return 0;
	if (address == UINT64_MAX) {
		g_watchAny[kind] = 1;
		return 1;
	}
	if (address > 0xFFFF)
		return 0;
	for (int i = 0; i < g_watchCount[kind]; i++)
		if (g_watchAddr[kind][i] == address)
			return 1;
	if (g_watchCount[kind] >= CHIMERA_WATCH_MAX)
		return 0;
	g_watchAddr[kind][g_watchCount[kind]++] = (uint16_t)address;
	return 1;
}
ECL_EXPORT void RemoveMemoryWatch(int32_t kind, int32_t scope, uint64_t address)
{
	if (kind < 0 || kind >= CHIMERA_WATCH_KINDS || scope != 0)
		return;
	if (address == UINT64_MAX) {
		g_watchAny[kind] = 0;
		return;
	}
	for (int i = 0; i < g_watchCount[kind]; i++) {
		if (g_watchAddr[kind][i] == address) {
			g_watchAddr[kind][i] = g_watchAddr[kind][--g_watchCount[kind]];
			break;
		}
	}
}
/* A read's byte and a write's byte may be replaced; an instruction may not */
ECL_EXPORT int32_t GetMemoryCallbackReplaceable(void) { return (1 << 1) | (1 << 2); }
/* The address of the instruction making the access being reported,
 * set at each instruction boundary above */
ECL_EXPORT const uint64_t *GetMemoryCallbackPc(void) { return &g_memPc; }

/* The registers, for the debugger's register box and the trace tools:
 * the eight 8-bit registers and their shadows, the index and alternate
 * pairs' other halves, SP and PC, and I and R. Writing them is Fuse's
 * debugger's own doing (z80_debugger_variables.c): a half takes the low
 * byte, a pair the low word, R its low seven bits and its high bit.
 * There is no executed-cycles export: Fuse's tstates count from the
 * last interrupt, not from power-on, so no honest total is at hand. */
#define CHIMERA_REG_COUNT 22
static const char *const kRegNames[CHIMERA_REG_COUNT] = {
	"A", "F", "B", "C", "D", "E", "H", "L",
	"A'", "F'", "B'", "C'", "D'", "E'", "H'", "L'",
	"IX", "IY", "SP", "PC", "I", "R",
};
static const uint8_t kRegBits[CHIMERA_REG_COUNT] = {
	8, 8, 8, 8, 8, 8, 8, 8,
	8, 8, 8, 8, 8, 8, 8, 8,
	16, 16, 16, 16, 8, 8,
};
ECL_EXPORT int32_t GetRegisterCount(void) { return g_inited ? CHIMERA_REG_COUNT : 0; }
ECL_EXPORT const char *GetRegisterName(int32_t i)
{
	return i >= 0 && i < CHIMERA_REG_COUNT ? kRegNames[i] : "";
}
ECL_EXPORT int32_t GetRegisterBits(int32_t i)
{
	return i >= 0 && i < CHIMERA_REG_COUNT ? kRegBits[i] : 0;
}
ECL_EXPORT int64_t GetRegisterValue(int32_t i)
{
	switch (i) {
	case 0: return z80.af.b.h;
	case 1: return z80.af.b.l;
	case 2: return z80.bc.b.h;
	case 3: return z80.bc.b.l;
	case 4: return z80.de.b.h;
	case 5: return z80.de.b.l;
	case 6: return z80.hl.b.h;
	case 7: return z80.hl.b.l;
	case 8: return z80.af_.b.h;
	case 9: return z80.af_.b.l;
	case 10: return z80.bc_.b.h;
	case 11: return z80.bc_.b.l;
	case 12: return z80.de_.b.h;
	case 13: return z80.de_.b.l;
	case 14: return z80.hl_.b.h;
	case 15: return z80.hl_.b.l;
	case 16: return z80.ix.w;
	case 17: return z80.iy.w;
	case 18: return z80.sp.w;
	case 19: return z80.pc.w;
	case 20: return z80.i;
	case 21: return (z80.r7 & 0x80) | (z80.r & 0x7f);
	default: return 0;
	}
}
/* Called as a void function; the engine decides from its presence that
 * registers can be written at all */
ECL_EXPORT void SetRegisterValue(int32_t i, int64_t value)
{
	switch (i) {
	case 0: z80.af.b.h = (libspectrum_byte)value; break;
	case 1: z80.af.b.l = (libspectrum_byte)value; break;
	case 2: z80.bc.b.h = (libspectrum_byte)value; break;
	case 3: z80.bc.b.l = (libspectrum_byte)value; break;
	case 4: z80.de.b.h = (libspectrum_byte)value; break;
	case 5: z80.de.b.l = (libspectrum_byte)value; break;
	case 6: z80.hl.b.h = (libspectrum_byte)value; break;
	case 7: z80.hl.b.l = (libspectrum_byte)value; break;
	case 8: z80.af_.b.h = (libspectrum_byte)value; break;
	case 9: z80.af_.b.l = (libspectrum_byte)value; break;
	case 10: z80.bc_.b.h = (libspectrum_byte)value; break;
	case 11: z80.bc_.b.l = (libspectrum_byte)value; break;
	case 12: z80.de_.b.h = (libspectrum_byte)value; break;
	case 13: z80.de_.b.l = (libspectrum_byte)value; break;
	case 14: z80.hl_.b.h = (libspectrum_byte)value; break;
	case 15: z80.hl_.b.l = (libspectrum_byte)value; break;
	case 16: z80.ix.w = (libspectrum_word)value; break;
	case 17: z80.iy.w = (libspectrum_word)value; break;
	case 18: z80.sp.w = (libspectrum_word)value; break;
	case 19: z80.pc.w = (libspectrum_word)value; break;
	case 20: z80.i = (libspectrum_byte)value; break;
	case 21: z80.r = (libspectrum_word)value; z80.r7 = (libspectrum_byte)value; break;
	default: break;
	}
}
ECL_EXPORT const char *GetRegisterRoles(void) { return "pc PC\nsp SP\nflags F\n"; }

/* For the tests: Fuse's own unit tests, run on the machine as it stands
 * (they switch through every machine, so they need every ROM, and they
 * write scratch files: the native runner's business). The number that
 * failed. */
int unittests_run(void);
ECL_EXPORT int DebugRunUnitTests(void) { return g_inited ? unittests_run() : -1; }

/* For the tests: the machine as it stands, written as a snapshot file by
 * Fuse (the format is the file name's extension). Native runner only. */
ECL_EXPORT int DebugWriteSnapshot(const char *path) { return g_inited ? snapshot_write(path) : -1; }

/* For the tests: how far the machine has run, and what it is. */
ECL_EXPORT uint64_t GetFrameCount(void) { return g_frames; }
ECL_EXPORT uint32_t GetTstates(void) { return tstates; }
ECL_EXPORT const char *DebugMachine(void)
{
	/* an answer to a tool is in no savestate */
	ECL_INVISIBLE static char text[64];
	snprintf(text, sizeof text, "%s", g_inited ? machine_current->id : "");
	return text;
}
ECL_EXPORT int DebugTapePlaying(void) { return g_inited ? tape_is_playing() : 0; }
