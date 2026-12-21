/* What both runners of the tests do with a core once they have its exports:
 * the native one (run-native.c) calls them directly, the sandboxed one
 * (run-wbx.c) through miniBox. One file, so that the two runs are asked the
 * same things in the same order.
 *
 *   <runner> ... [--roms DIR] [--frames N] [--every K] [--press F:N:MASK]...
 *                [--exercise] [--set NAME=VALUE]...
 *                [--rerecord] [--save-state FILE --at F] [--state FILE]
 *                [--ppm FILE [--ppm-at F]] [--dump-ram FILE]
 *
 * --roms DIR        where the machines' ROM files are (48.rom and the rest,
 *                   by Fuse's names for them); the runner hands every .rom
 *                   file in it to the core, as the frontend hands firmware
 * --press F:N:MASK  from frame F (the first is 1) for N frames, these
 *                   buttons (hex; bit 0 is the first button the package
 *                   declares, the key 1)
 * --exercise        buttons pressed by a fixed pattern, the same in both
 *                   runners
 * --every K         a line of digest every K frames, and always one at the end
 * --set NAME=VALUE  one of the package's settings (machine, joystick_1,
 *                   tape_loading, ...)
 * --rerecord        a state saved and loaded before every frame (sandbox)
 * --save-state FILE --at F   after frame F, save a state to FILE and stop
 * --state FILE      carry on from a state another process saved
 * --ppm FILE [--ppm-at F]    the picture after frame F (the last one without
 *                   --ppm-at), as a file a person can look at
 * --dump-ram FILE   the machine's memory after the run
 * --write-snapshot FILE   (native) the machine after the run, as a snapshot
 *                   file Fuse writes; the extension says the format
 * --unittests       (native) instead of running frames, run Fuse's own unit
 *                   tests on the machine; the exit code is how many failed
 * --fixtures DIR    (native) the files those tests read, which Fuse keeps in
 *                   its lib/tests: they are put where the tests look
 * --trace-out FILE  the CPU trace, drained every frame exactly as the engine
 *                   drains it (one line a record)
 * --trace-from N    trace from frame N (default 1)
 * --trace-frames N  trace for N frames, then stop (0 = to the end)
 * --trace-hold      do not drain between frames; drain once at the end (to
 *                   fill the core's trace buffer)
 * --dump-registers  print the register count, each register and the roles
 *                   after the run
 * --set-register INDEX:VALUE[:FRAME]
 *                   write a register before FRAME (default 1)
 * --memcb-scopes    print the core's memory callback scopes and which kinds
 *                   may be replaced
 * --memwatch KIND:SCOPE:ADDR[:FRAME]
 *                   watch an address (KIND exec/read/write or 0/1/2, ADDR a
 *                   number or any) from FRAME
 * --memwatch-remove KIND:SCOPE:ADDR:FRAME
 *                   stop watching it before FRAME
 * --memwatch-fill KIND:SCOPE:COUNT[:BASE]
 *                   try to add COUNT watches from BASE (the table-full
 *                   refusal, printed per attempt)
 * --memreplace KIND:SCOPE:ADDR:VALUE
 *                   when a hit matches, answer with VALUE as the access's
 *                   replacement byte. Hits are counted and printed at the end
 */
#ifndef CHIMERA_FUSE_GATE_HARNESS_H_
#define CHIMERA_FUSE_GATE_HARNESS_H_

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct harness_core {
	int (*Init)(void);
	const char *(*GetLoadError)(void);
	void (*FrameAdvance)(uint64_t);
	int (*InputWasRead)(void);
	int16_t *(*GetAudio)(void);
	int (*GetAudioSampleCount)(void);
	uint32_t *(*GetVideoBgra)(void);
	int (*GetVideoWidth)(void);
	int (*GetVideoHeight)(void);
	int (*GetVsyncNumerator)(void);
	uint8_t *(*GetMemoryDomainPtr)(int);
	int64_t (*GetMemoryDomainSize)(int);
	int (*GetVsyncDenominator)(void);
	const char *(*DebugMachine)(void);
	uint32_t (*GetTstates)(void);
	int (*DebugTapePlaying)(void);
	/* the native runner's; null in the sandbox */
	int (*DebugRunUnitTests)(void);
	int (*DebugWriteSnapshot)(const char *);
	/* the sandbox's; null natively */
	int (*seal)(void);
	int (*save)(uint8_t **buf, size_t *len);
	int (*load)(const uint8_t *buf, size_t len);
	/* the debugger tooling (trace, registers, memory callbacks); any may be
	 * null when the core has no such export, and the options that need one
	 * then fail */
	void (*TraceSetEnabled)(int32_t);
	int32_t (*TraceGetLineCount)(void);
	const char *(*TraceGetBuffer)(void);
	int32_t (*TraceGetUsedBytes)(void);
	void (*TraceClear)(void);
	int32_t (*TraceGetOverflow)(void);
	const char *(*TraceGetHeader)(void);
	const char *(*GetRegisterRoles)(void);
	int32_t (*GetRegisterCount)(void);
	const char *(*GetRegisterName)(int32_t);
	int32_t (*GetRegisterBits)(int32_t);
	int64_t (*GetRegisterValue)(int32_t);
	void (*SetRegisterValue)(int32_t, int64_t);
	const char *(*GetMemoryCallbackScopes)(void);
	void (*SetMemoryCallback)(uint64_t);
	int32_t (*AddMemoryWatch)(int32_t, int32_t, uint64_t);
	void (*RemoveMemoryWatch)(int32_t, int32_t, uint64_t);
	int32_t (*GetMemoryCallbackReplaceable)(void);
	/* the sandbox's callback slot address; null natively (the dispatch
	 * function itself is handed over there) */
	uint64_t (*MemcbDispatchAddr)(void);
	const uint64_t *(*GetMemoryCallbackPc)(void);
};

#define HARNESS_MAX_EVENTS 64
struct harness_event { uint64_t from, count, mask; };
#define HARNESS_MAX_MEMACTS 80
struct harness_memact { int kind, scope; uint64_t addr; uint64_t frame; int add; };
struct harness_opts {
	uint64_t frames, every, save_at, ppm_at;
	int rerecord, exercise, unittests;
	const char *write_snapshot, *fixtures;
	char settings[1024];      /* as the options give them, the object still open */
	char settings_json[1032]; /* the settings a runner hands the core, as the frontend would */
	const char *roms, *save_state, *state, *ppm, *dump_ram;
	struct harness_event press[HARNESS_MAX_EVENTS];
	int presses;
	const char *trace_out;
	uint64_t trace_from, trace_frames;
	int trace_hold, dump_registers, memcb_scopes;
	int regsets;
	struct { int index; int64_t value; uint64_t frame; } regset[16];
	int memacts;
	struct harness_memact memact[HARNESS_MAX_MEMACTS];
	int memreplaces;
	struct { int kind, scope; uint64_t addr, value; } memreplace[16];
};

/* A memory watch kind: exec/read/write or 0/1/2, then *end at the rest. */
static int harness_memcb_parse_kind(const char *s, const char **end)
{
	if (!strncmp(s, "exec", 4)) { *end = s + 4; return 0; }
	if (!strncmp(s, "read", 4)) { *end = s + 4; return 1; }
	if (!strncmp(s, "write", 5)) { *end = s + 5; return 2; }
	char *e;
	long v = strtol(s, &e, 0);
	*end = e;
	return (int)v;
}

/* KIND:SCOPE:ADDR[:FRAME], ADDR a number or "any". */
static int harness_memcb_parse_spec(const char *s, int *kind, int *scope, uint64_t *addr, uint64_t *frame)
{
	const char *p = s;
	int k = harness_memcb_parse_kind(s, &p);
	if (p == s || *p != ':')
		return 0;
	char *e;
	long sc = strtol(p + 1, &e, 10);
	if (e == p + 1 || *e != ':')
		return 0;
	p = e + 1;
	uint64_t ad;
	if (!strncmp(p, "any", 3) && (p[3] == ':' || p[3] == '\0')) {
		ad = UINT64_MAX;
		p += 3;
	} else {
		ad = strtoull(p, &e, 0);
		if (e == p)
			return 0;
		p = e;
	}
	uint64_t fr = 0;
	if (*p == ':') {
		fr = strtoull(p + 1, &e, 0);
		p = e;
	}
	if (*p != '\0')
		return 0;
	*kind = k;
	*scope = (int)sc;
	*addr = ad;
	*frame = fr;
	return 1;
}

/* The options from argv[first...]. 0 with a message when one is not one. */
static int harness_parse(int argc, char **argv, int first, struct harness_opts *o)
{
	memset(o, 0, sizeof *o);
	o->frames = 300;
	o->trace_from = 1;
	strcpy(o->settings, "{");
	for (int i = first; i < argc; i++) {
		const char *a = argv[i];
		if (!strcmp(a, "--rerecord")) { o->rerecord = 1; continue; }
		if (!strcmp(a, "--exercise")) { o->exercise = 1; continue; }
		if (!strcmp(a, "--unittests")) { o->unittests = 1; continue; }
		if (!strcmp(a, "--trace-hold")) { o->trace_hold = 1; continue; }
		if (!strcmp(a, "--dump-registers")) { o->dump_registers = 1; continue; }
		if (!strcmp(a, "--memcb-scopes")) { o->memcb_scopes = 1; continue; }
		if (i + 1 >= argc) {
			fprintf(stderr, "%s wants a value, or is not an option\n", a);
			return 0;
		}
		const char *v = argv[++i];
		if (!strcmp(a, "--frames")) o->frames = strtoull(v, NULL, 10);
		else if (!strcmp(a, "--every")) o->every = strtoull(v, NULL, 10);
		else if (!strcmp(a, "--at")) o->save_at = strtoull(v, NULL, 10);
		else if (!strcmp(a, "--roms")) o->roms = v;
		else if (!strcmp(a, "--set")) {
			const char *eq = strchr(v, '=');
			const size_t used = strlen(o->settings);
			if (!eq || used + strlen(v) + 8 > sizeof o->settings) {
				fprintf(stderr, "--set wants <name>=<value>, not %s\n", v);
				return 0;
			}
			snprintf(o->settings + used, sizeof o->settings - used, "%s\"%.*s\":\"%s\"", used > 1 ? "," : "",
			         (int)(eq - v), v, eq + 1);
		}
		else if (!strcmp(a, "--save-state")) o->save_state = v;
		else if (!strcmp(a, "--state")) o->state = v;
		else if (!strcmp(a, "--ppm")) o->ppm = v;
		else if (!strcmp(a, "--ppm-at")) o->ppm_at = strtoull(v, NULL, 10);
		else if (!strcmp(a, "--dump-ram")) o->dump_ram = v;
		else if (!strcmp(a, "--write-snapshot")) o->write_snapshot = v;
		else if (!strcmp(a, "--fixtures")) o->fixtures = v;
		else if (!strcmp(a, "--press")) {
			unsigned long long from, count, mask;
			if (o->presses >= HARNESS_MAX_EVENTS || sscanf(v, "%llu:%llu:%llx", &from, &count, &mask) != 3) {
				fprintf(stderr, "--press wants <frame>:<frames>:<hex mask>, not %s\n", v);
				return 0;
			}
			o->press[o->presses++] = (struct harness_event){ from, count, mask };
		}
		else if (!strcmp(a, "--trace-out")) o->trace_out = v;
		else if (!strcmp(a, "--trace-from")) o->trace_from = strtoull(v, NULL, 0);
		else if (!strcmp(a, "--trace-frames")) o->trace_frames = strtoull(v, NULL, 0);
		else if (!strcmp(a, "--set-register")) {
			char *end;
			long idx = strtol(v, &end, 0);
			long long val = 0;
			uint64_t frame = 1;
			int ok = end != v && *end == ':' && o->regsets < 16;
			if (ok) {
				val = strtoll(end + 1, &end, 0);
				ok = end != v;
			}
			if (ok && *end == ':') frame = strtoull(end + 1, &end, 0);
			if (!ok || *end != '\0') {
				fprintf(stderr, "--set-register wants <index>:<value>[:<frame>], not %s\n", v);
				return 0;
			}
			o->regset[o->regsets].index = (int)idx;
			o->regset[o->regsets].value = (int64_t)val;
			o->regset[o->regsets].frame = frame;
			o->regsets++;
		}
		else if (!strcmp(a, "--memwatch") || !strcmp(a, "--memwatch-remove")) {
			struct harness_memact *m;
			if (o->memacts >= HARNESS_MAX_MEMACTS) {
				fprintf(stderr, "%s: too many watches\n", a);
				return 0;
			}
			m = &o->memact[o->memacts];
			if (!harness_memcb_parse_spec(v, &m->kind, &m->scope, &m->addr, &m->frame)) {
				fprintf(stderr, "%s wants <kind>:<scope>:<address>[:<frame>], not %s\n", a, v);
				return 0;
			}
			m->add = !strcmp(a, "--memwatch");
			o->memacts++;
		}
		else if (!strcmp(a, "--memwatch-fill")) {
			const char *p = v;
			int kind = harness_memcb_parse_kind(p, &p);
			long scope = 0, count = 0;
			uint64_t base = 0;
			char *e = NULL;
			int ok = p != v && *p == ':';
			if (ok) { scope = strtol(p + 1, &e, 10); ok = e != p + 1 && *e == ':'; }
			if (ok) { count = strtol(e + 1, &e, 0); ok = e != NULL; }
			if (ok && *e == ':') base = strtoull(e + 1, &e, 0);
			if (!ok || !e || *e != '\0' || count < 0 || o->memacts + count > HARNESS_MAX_MEMACTS) {
				fprintf(stderr, "--memwatch-fill wants <kind>:<scope>:<count>[:<base>], not %s\n", v);
				return 0;
			}
			for (long k = 0; k < count; k++) {
				struct harness_memact *m = &o->memact[o->memacts++];
				m->kind = kind;
				m->scope = (int)scope;
				m->addr = base + (uint64_t)k;
				m->frame = 0;
				m->add = 1;
			}
		}
		else if (!strcmp(a, "--memreplace")) {
			uint64_t value = 0;
			if (o->memreplaces >= 16 ||
			    !harness_memcb_parse_spec(v, &o->memreplace[o->memreplaces].kind,
			                              &o->memreplace[o->memreplaces].scope,
			                              &o->memreplace[o->memreplaces].addr, &value)) {
				fprintf(stderr, "--memreplace wants <kind>:<scope>:<address>:<value>, not %s\n", v);
				return 0;
			}
			o->memreplace[o->memreplaces++].value = value; /* the spec's last field */
		} else {
			fprintf(stderr, "no such option: %s\n", a);
			return 0;
		}
	}
	snprintf(o->settings_json, sizeof o->settings_json, "%s}", o->settings);
	if (o->save_state && !o->save_at) {
		fprintf(stderr, "--save-state wants --at <a frame of the run>\n");
		return 0;
	}
	return 1;
}


static uint64_t harness_hash(uint64_t h, const void *data, size_t bytes)
{
	const uint8_t *p = (const uint8_t *)data;
	for (size_t i = 0; i < bytes; i++)
		h = (h ^ p[i]) * 0x100000001b3ull;
	return h;
}
#define HARNESS_HASH_START 0xcbf29ce484222325ull

/* The buttons of a frame when --exercise is given: a fixed pattern that
 * changes every few frames and holds one or two at a time - any of the forty
 * keys, or a direction or the fire button of the first joystick. Never the
 * tape's buttons or Reset (bits 40 to 42): a machine that is reset every
 * few frames shows nothing. */
static uint64_t harness_exercise(uint64_t frame)
{
	uint64_t x = (frame / 6) * 6364136223846793005ull + 1442695040888963407ull;
	x ^= x >> 33;
	if ((x & 3) == 0)
		return 0;
	uint64_t a = (x >> 8) % 45, b = (x >> 20) % 45;
	a = a < 40 ? a : a + 3;
	b = b < 40 ? b : b + 3;
	return (1ull << a) | ((x & 3) == 3 ? 1ull << b : 0);
}

/* What a run has added up so far; a state file carries it, so that a run
 * carried on in another process ends with the sums of one that never stopped. */
struct harness_sums { uint64_t frame, input_frames, audio_samples, audio_hash, video_hash; };
#define HARNESS_STATE_MAGIC "fuse-gate-state-1"

static void harness_line(const struct harness_core *c, const struct harness_sums *s, const char *what)
{
	const int w = c->GetVideoWidth(), h = c->GetVideoHeight();
	const int64_t ram = c->GetMemoryDomainSize(0);
	printf("%s frame=%" PRIu64 " tstates=%u tape=%d inputFrames=%" PRIu64 " audioPairs=%" PRIu64
	       " audioHash=%016" PRIx64 " ramBytes=%" PRId64 " ramHash=%016" PRIx64
	       " video=%dx%d videoHash=%016" PRIx64 " videosHash=%016" PRIx64 "\n",
	       what, s->frame, c->GetTstates(), c->DebugTapePlaying(), s->input_frames, s->audio_samples, s->audio_hash, ram,
	       harness_hash(HARNESS_HASH_START, c->GetMemoryDomainPtr(0), (size_t)ram), w, h,
	       harness_hash(HARNESS_HASH_START, c->GetVideoBgra(), (size_t)w * (size_t)h * 4), s->video_hash);
	fflush(stdout);
}

/* The picture as a PPM: the simplest file a viewer opens. */
static void harness_ppm(const struct harness_core *c, const char *path)
{
	const int w = c->GetVideoWidth(), h = c->GetVideoHeight();
	const uint32_t *p = c->GetVideoBgra();
	FILE *f = fopen(path, "wb");
	if (!f) {
		fprintf(stderr, "cannot write %s\n", path);
		return;
	}
	fprintf(f, "P6\n%d %d\n255\n", w, h);
	for (int i = 0; i < w * h; i++) {
		const uint8_t rgb[3] = { (uint8_t)(p[i] >> 16), (uint8_t)(p[i] >> 8), (uint8_t)p[i] };
		fwrite(rgb, 1, 3, f);
	}
	fclose(f);
}

/* Drain the core's trace buffer into the file, one line a record, and
 * clear it - what the engine does once a frame. Returns the line count. */
static long harness_trace_drain(const struct harness_core *c, FILE *trace_file, int *overflow)
{
	const int32_t lines = c->TraceGetLineCount();
	const char *buf = lines > 0 ? c->TraceGetBuffer() : NULL;
	const int32_t used = buf && c->TraceGetUsedBytes ? c->TraceGetUsedBytes() : -1;
	long written = 0;
	if (buf && used > 0) {
		const char *p = buf, *end = buf + used;
		while (p < end) {
			const char *z = memchr(p, '\0', (size_t)(end - p));
			const char *rec_end = z ? z : end;
			fwrite(p, 1, (size_t)(rec_end - p), trace_file);
			fputc('\n', trace_file);
			written++;
			p = rec_end + 1;
		}
	} else if (buf) {
		const char *p = buf;
		for (int32_t i = 0; i < lines; i++) {
			const size_t n = strlen(p);
			fwrite(p, 1, n, trace_file);
			fputc('\n', trace_file);
			written++;
			p += n + 1;
		}
	}
	if (c->TraceGetOverflow && c->TraceGetOverflow())
		*overflow = 1;
	c->TraceClear();
	return written;
}

/* The memory callbacks' other end: the runners hand this function's
 * address to the core (native directly, the sandbox through miniBox's
 * callback slot 4, as the engine does), and it counts hits per watch
 * the run registered, so native and sandbox print the same lines. */
#define HARNESS_MEMCB_MAXW 80
struct harness_memcb_watch { int kind, scope, active; uint64_t addr, firstValue, lastValue, lastPc; long hits; int hasValue; };
static struct harness_memcb_watch harness_memcb_watches[HARNESS_MEMCB_MAXW];
static int harness_memcb_nwatches;
static long harness_memcb_total;
static const uint64_t *harness_memcb_pcPtr;
struct harness_memcb_replace { int kind, scope; uint64_t addr, value; };
static struct harness_memcb_replace harness_memcb_replaces[16];
static int harness_memcb_nreplaces;

static uintptr_t harness_memcb_dispatch(uintptr_t kind, uintptr_t scope, uintptr_t address, uintptr_t value, uintptr_t size, uintptr_t replacement)
{
	(void)size;
	harness_memcb_total++;
	for (int i = 0; i < harness_memcb_nwatches; i++) {
		struct harness_memcb_watch *w = &harness_memcb_watches[i];
		if (w->active && w->kind == (int)kind && w->scope == (int)scope &&
		    (w->addr == UINT64_MAX || w->addr == address)) {
			w->hits++;
			if (!w->hasValue) { w->firstValue = value; w->hasValue = 1; }
			w->lastValue = value;
			if (harness_memcb_pcPtr)
				w->lastPc = *harness_memcb_pcPtr;
		}
	}
	/* a replacement rule: answer with its value in the caller's slot
	 * (a guest pointer in the sandbox, as the engine writes it there) */
	if (replacement)
		for (int i = 0; i < harness_memcb_nreplaces; i++) {
			const struct harness_memcb_replace *r = &harness_memcb_replaces[i];
			if (r->kind == (int)kind && r->scope == (int)scope &&
			    (r->addr == UINT64_MAX || r->addr == address)) {
				*(uint64_t *)(uintptr_t)replacement = r->value;
				return 1;
			}
		}
	return 0;
}

static void harness_memcb_register(int kind, int scope, uint64_t addr)
{
	for (int i = 0; i < harness_memcb_nwatches; i++)
		if (harness_memcb_watches[i].kind == kind && harness_memcb_watches[i].scope == scope &&
		    harness_memcb_watches[i].addr == addr) {
			harness_memcb_watches[i].active = 1;
			return;
		}
	if (harness_memcb_nwatches < HARNESS_MEMCB_MAXW) {
		struct harness_memcb_watch *w = &harness_memcb_watches[harness_memcb_nwatches++];
		memset(w, 0, sizeof *w);
		w->kind = kind;
		w->scope = scope;
		w->addr = addr;
		w->active = 1;
	}
}

static void harness_memcb_unregister(int kind, int scope, uint64_t addr)
{
	for (int i = 0; i < harness_memcb_nwatches; i++)
		if (harness_memcb_watches[i].kind == kind && harness_memcb_watches[i].scope == scope &&
		    harness_memcb_watches[i].addr == addr)
			harness_memcb_watches[i].active = 0;
}

/* The --memwatch actions due before this frame, in the order given. */
static void harness_memcb_apply(const struct harness_core *c, const struct harness_opts *o, uint64_t frame)
{
	for (int i = 0; i < o->memacts; i++) {
		const struct harness_memact *a = &o->memact[i];
		if (a->frame != frame)
			continue;
		if (a->add) {
			const int32_t r = c->AddMemoryWatch(a->kind, a->scope, a->addr);
			printf("memcb-add %d %d %llx = %d\n", a->kind, a->scope,
			       (unsigned long long)a->addr, (int)r);
			if (r == 1)
				harness_memcb_register(a->kind, a->scope, a->addr);
		} else {
			c->RemoveMemoryWatch(a->kind, a->scope, a->addr);
			printf("memcb-remove %d %d %llx\n", a->kind, a->scope,
			       (unsigned long long)a->addr);
			harness_memcb_unregister(a->kind, a->scope, a->addr);
		}
		fflush(stdout);
	}
}

/* Init has not been called. The process's exit code. */
static int harness_run(const struct harness_core *c, const struct harness_opts *o)
{
	if ((o->rerecord || o->save_state || o->state) && !c->save) {
		fprintf(stderr, "states are the sandbox's: this runner has none\n");
		return 2;
	}
	if (!c->Init()) {
		fprintf(stderr, "Init: %s\n", c->GetLoadError());
		return 1;
	}
	/* the machine as it stands after Init is what every state is against */
	if (c->seal && !c->seal())
		return 1;
	printf("machine=%s framesPerSecond=%d/%d\n", c->DebugMachine(), c->GetVsyncNumerator(), c->GetVsyncDenominator());
	if (o->unittests) {
		if (!c->DebugRunUnitTests) {
			fprintf(stderr, "Fuse's unit tests are the native runner's\n");
			return 2;
		}
		const int failed = c->DebugRunUnitTests();
		printf("unittests failed=%d\n", failed);
		return failed ? 1 : 0;
	}

	/* the trace: drained after every traced frame, as the engine drains
	 * it, and written one line a record */
	FILE *trace_file = NULL;
	long trace_lines = 0;
	int trace_overflow = 0, tracing = 0;
	if (o->trace_out) {
		if (!c->TraceSetEnabled || !c->TraceGetLineCount || !c->TraceGetBuffer || !c->TraceClear) {
			fprintf(stderr, "the core has no trace exports\n");
			return 2;
		}
		trace_file = fopen(o->trace_out, "wb");
		if (!trace_file) {
			fprintf(stderr, "cannot write %s\n", o->trace_out);
			return 2;
		}
		if (c->TraceGetHeader)
			printf("trace-header %s\n", c->TraceGetHeader());
	}
	if (o->dump_registers && !c->GetRegisterCount) {
		fprintf(stderr, "the core has no register exports\n");
		return 2;
	}
	if (o->regsets && !c->SetRegisterValue) {
		fprintf(stderr, "the core cannot write registers\n");
		return 2;
	}
	/* the memory callbacks: hand the core the dispatch address (as the
	 * engine does before Init), list the scopes when asked, then run
	 * the frame-0 watch actions in their given order */
	int memcb_installed = 0;
	if (o->memcb_scopes || o->memacts || o->memreplaces) {
		if (!c->GetMemoryCallbackScopes || !c->SetMemoryCallback || !c->AddMemoryWatch || !c->RemoveMemoryWatch) {
			fprintf(stderr, "the core has no memory callback exports\n");
			return 2;
		}
		if (o->memcb_scopes) {
			const char *names = c->GetMemoryCallbackScopes();
			int idx = 0;
			if (names)
				for (const char *p = names; *p;) {
					const char *nl = strchr(p, '\n');
					const size_t len = nl ? (size_t)(nl - p) : strlen(p);
					printf("memcb-scope %d %.*s\n", idx++, (int)len, p);
					p += len + (nl ? 1 : 0);
				}
			if (c->GetMemoryCallbackReplaceable)
				printf("memcb-replaceable %d\n", c->GetMemoryCallbackReplaceable());
		}
		c->SetMemoryCallback(c->MemcbDispatchAddr ? c->MemcbDispatchAddr()
		                                           : (uint64_t)(uintptr_t)&harness_memcb_dispatch);
		if (c->GetMemoryCallbackPc)
			harness_memcb_pcPtr = c->GetMemoryCallbackPc();
		memcb_installed = 1;
		harness_memcb_nreplaces = o->memreplaces;
		memcpy(harness_memcb_replaces, o->memreplace, sizeof harness_memcb_replaces);
		for (int i = 0; i < o->memreplaces; i++)
			printf("memcb-replace kind=%d scope=%d addr=%llx value=%llu\n",
			       o->memreplace[i].kind, o->memreplace[i].scope,
			       (unsigned long long)o->memreplace[i].addr,
			       (unsigned long long)o->memreplace[i].value);
		harness_memcb_apply(c, o, 0);
	}

	struct harness_sums s = { 0, 0, 0, HARNESS_HASH_START, HARNESS_HASH_START };
	if (o->state) {
		FILE *f = fopen(o->state, "rb");
		char magic[sizeof HARNESS_STATE_MAGIC];
		uint64_t len = 0;
		if (!f || fread(magic, 1, sizeof magic, f) != sizeof magic || memcmp(magic, HARNESS_STATE_MAGIC, sizeof magic) ||
		    fread(&s, sizeof s, 1, f) != 1 || fread(&len, sizeof len, 1, f) != 1) {
			fprintf(stderr, "%s is not a state of these tests\n", o->state);
			return 2;
		}
		uint8_t *buf = (uint8_t *)malloc(len ? len : 1);
		if (!buf || fread(buf, 1, len, f) != len) {
			fprintf(stderr, "%s is cut short\n", o->state);
			return 2;
		}
		fclose(f);
		if (!c->load(buf, len))
			return 1;
		free(buf);
	}

	while (s.frame < o->frames) {
		const uint64_t f = s.frame + 1;
		if (o->rerecord) {
			uint8_t *buf = NULL;
			size_t len = 0;
			if (!c->save(&buf, &len))
				return 1;
			/* the tests' control: once, half way, the state loaded is the
			 * one from the frame before - a state that is not this moment's
			 * must show in what the run ends with */
			static uint8_t *before;
			static size_t before_len;
			const char *stale = getenv("HARNESS_BREAK_STALE_STATE");
			if (stale && *stale && before && f == o->frames / 2) {
				if (!c->load(before, before_len))
					return 1;
			} else if (!c->load(buf, len)) {
				return 1;
			}
			free(before);
			before = buf;
			before_len = len;
		}
		/* after a state load there: a load rewrites the guest's memory but
		 * not its invisible tracing flag, watches or registers' wish */
		if (trace_file && !tracing && f >= o->trace_from &&
		    (o->trace_frames == 0 || f < o->trace_from + o->trace_frames)) {
			c->TraceSetEnabled(1);
			tracing = 1;
		}
		for (int r = 0; r < o->regsets; r++)
			if (f == o->regset[r].frame) {
				c->SetRegisterValue(o->regset[r].index, o->regset[r].value);
				printf("set-register %d %lld at frame %" PRIu64 "\n", o->regset[r].index,
				       (long long)o->regset[r].value, f);
			}
		if (memcb_installed)
			harness_memcb_apply(c, o, f);
		uint64_t keys = o->exercise ? harness_exercise(f) : 0;
		for (int i = 0; i < o->presses; i++)
			if (f >= o->press[i].from && f < o->press[i].from + o->press[i].count)
				keys |= o->press[i].mask;
		c->FrameAdvance(keys);
		if (tracing && !o->trace_hold) {
			trace_lines += harness_trace_drain(c, trace_file, &trace_overflow);
			if (o->trace_frames > 0 && f - o->trace_from + 1 >= o->trace_frames) {
				c->TraceSetEnabled(0);
				tracing = 0;
			}
		} else if (tracing && o->trace_frames > 0 && f - o->trace_from + 1 >= o->trace_frames) {
			/* held, but the traced frames are done: drain what fits now
			 * (disabling alone would clear the buffer) */
			trace_lines += harness_trace_drain(c, trace_file, &trace_overflow);
			c->TraceSetEnabled(0);
			tracing = 0;
		}
		s.frame = f;
		s.input_frames += c->InputWasRead() ? 1 : 0;
		const int n = c->GetAudioSampleCount();
		if (n > 0) {
			s.audio_samples += (uint64_t)n;
			s.audio_hash = harness_hash(s.audio_hash, c->GetAudio(), (size_t)n * 4);
		}
		/* every frame's picture, added up: a picture that was wrong for one
		 * frame in the middle shows at the end */
		s.video_hash = harness_hash(s.video_hash, c->GetVideoBgra(),
		                            (size_t)c->GetVideoWidth() * (size_t)c->GetVideoHeight() * 4);
		if (o->every && f % o->every == 0 && f != o->frames)
			harness_line(c, &s, "at");
		if (o->ppm && o->ppm_at == f)
			harness_ppm(c, o->ppm);
		if (o->save_state && f == o->save_at) {
			uint8_t *buf = NULL;
			size_t len = 0;
			if (!c->save(&buf, &len))
				return 1;
			FILE *out = fopen(o->save_state, "wb");
			const uint64_t len64 = len;
			if (!out || fwrite(HARNESS_STATE_MAGIC, 1, sizeof HARNESS_STATE_MAGIC, out) != sizeof HARNESS_STATE_MAGIC ||
			    fwrite(&s, sizeof s, 1, out) != 1 || fwrite(&len64, sizeof len64, 1, out) != 1 ||
			    fwrite(buf, 1, len, out) != len || fclose(out) != 0) {
				fprintf(stderr, "cannot write %s\n", o->save_state);
				return 2;
			}
			printf("saved frame=%" PRIu64 " bytes=%zu\n", f, len);
			return 0;
		}
	}
	harness_line(c, &s, "end");
	if (trace_file) {
		if (tracing && o->trace_hold)
			trace_lines += harness_trace_drain(c, trace_file, &trace_overflow);
		if (tracing)
			c->TraceSetEnabled(0);
		fclose(trace_file);
		printf("trace lines %ld overflow %d\n", trace_lines, trace_overflow);
	}
	if (memcb_installed) {
		printf("memcb hits %ld\n", harness_memcb_total);
		for (int i = 0; i < harness_memcb_nwatches; i++) {
			const struct harness_memcb_watch *w = &harness_memcb_watches[i];
			printf("memcb-watch kind=%d scope=%d addr=%llx hits=%ld value=%llu last=%llu lastpc=%llx\n",
			       w->kind, w->scope, (unsigned long long)w->addr, w->hits,
			       (unsigned long long)(w->hasValue ? w->firstValue : 0),
			       (unsigned long long)w->lastValue,
			       (unsigned long long)w->lastPc);
		}
		fflush(stdout);
	}
	if (o->dump_registers) {
		const int32_t n = c->GetRegisterCount();
		printf("registers %d\n", n);
		if (c->GetRegisterRoles) {
			const char *roles = c->GetRegisterRoles();
			if (roles)
				for (const char *p = roles; *p;) {
					const char *nl = strchr(p, '\n');
					const size_t len = nl ? (size_t)(nl - p) : strlen(p);
					if (len > 0)
						printf("register-role %.*s\n", (int)len, p);
					p += len + (nl ? 1 : 0);
				}
		}
		for (int32_t i = 0; i < n; i++) {
			const char *name = c->GetRegisterName ? c->GetRegisterName(i) : "";
			printf("register %d '%s' %d %lld\n", i, name ? name : "",
			       c->GetRegisterBits ? c->GetRegisterBits(i) : 32,
			       (long long)c->GetRegisterValue(i));
		}
		fflush(stdout);
	}
	if (o->ppm && !o->ppm_at)
		harness_ppm(c, o->ppm);
	if (o->write_snapshot) {
		if (!c->DebugWriteSnapshot || c->DebugWriteSnapshot(o->write_snapshot) != 0) {
			fprintf(stderr, "cannot write the snapshot %s\n", o->write_snapshot);
			return 2;
		}
	}
	if (o->dump_ram) {
		FILE *out = fopen(o->dump_ram, "wb");
		if (!out || fwrite(c->GetMemoryDomainPtr(0), 1, (size_t)c->GetMemoryDomainSize(0), out) !=
		                    (size_t)c->GetMemoryDomainSize(0) || fclose(out) != 0) {
			fprintf(stderr, "cannot write %s\n", o->dump_ram);
			return 2;
		}
	}
	return 0;
}

#endif
