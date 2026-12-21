#define _GNU_SOURCE
/* Runs the core (core.wbx) in the sandbox the way the frontend does: the
 * program mounted under its own name, "rom.name" and "settings" beside it,
 * Init, the machine sealed, and then a frame at a time by the harness the
 * native runner uses (gate-harness.h).
 *
 *   run-wbx <core.wbx> <program, or - for none> [options]
 *
 * The options are the harness's; the states are miniBox's.
 */
#include <dirent.h>
#include <limits.h>

#include "minibox.h"

#include "gate-harness.h"

static mb_host *g_host;

typedef struct { FILE *f; } freader;
static intptr_t file_read(uintptr_t ud, uint8_t *data, uintptr_t size)
{
	return (intptr_t)fread(data, 1, size, ((freader *)ud)->f);
}

typedef struct { uint8_t *b; size_t len, cap, pos; } membuf;
static int32_t mem_write(uintptr_t ud, const uint8_t *d, uintptr_t n)
{
	membuf *m = (membuf *)ud;
	if (m->len + n > m->cap) {
		size_t cap = m->cap ? m->cap * 2 : ((size_t)1 << 20);
		while (cap < m->len + n)
			cap *= 2;
		uint8_t *b = (uint8_t *)realloc(m->b, cap);
		if (!b)
			return -1;
		m->b = b;
		m->cap = cap;
	}
	memcpy(m->b + m->len, d, n);
	m->len += n;
	return 0;
}
static intptr_t mem_read(uintptr_t ud, uint8_t *d, uintptr_t n)
{
	membuf *m = (membuf *)ud;
	size_t left = m->len - m->pos;
	if (n > left)
		n = left;
	memcpy(d, m->b + m->pos, n);
	m->pos += n;
	return (intptr_t)n;
}

/* the machine as Init left it is what every state is against */
static int do_seal(void)
{
	mb_return r;
	wbx_deactivate_host(g_host, &r);
	wbx_seal(g_host, &r);
	if (r.error_message[0]) {
		fprintf(stderr, "run-wbx: seal: %s\n", (const char *)r.error_message);
		return 0;
	}
	wbx_activate_host(g_host, &r);
	return 1;
}
static int do_save(uint8_t **buf, size_t *len)
{
	membuf m = { 0 };
	mb_return r;
	wbx_save_state(g_host, mem_write, (uintptr_t)&m, &r);
	if (r.error_message[0]) {
		fprintf(stderr, "run-wbx: save: %s\n", (const char *)r.error_message);
		free(m.b);
		return 0;
	}
	*buf = m.b;
	*len = m.len;
	return 1;
}
static int do_load(const uint8_t *buf, size_t len)
{
	membuf m = { (uint8_t *)buf, len, len, 0 };
	mb_return r;
	wbx_load_state(g_host, mem_read, (uintptr_t)&m, &r);
	if (r.error_message[0]) {
		fprintf(stderr, "run-wbx: load: %s\n", (const char *)r.error_message);
		return 0;
	}
	return 1;
}

static uintptr_t proc(const char *name)
{
	mb_return r;
	wbx_get_proc_addr(g_host, name, &r);
	if (r.error_message[0] || !r.data) {
		fprintf(stderr, "run-wbx: the core has no %s %s\n", name, (const char *)r.error_message);
		exit(2);
	}
	return r.data;
}

/* an export a core may not have; 0 when it has not */
static uintptr_t opt_proc(const char *name)
{
	mb_return r;
	wbx_get_proc_addr(g_host, name, &r);
	return r.error_message[0] || !r.data ? 0 : r.data;
}

/* the debugger tooling, resolved optionally */
typedef void (*trace_set_fn)(int32_t);
typedef int32_t (*i32fn)(void);
typedef uintptr_t (*ptrfn)(void);
typedef uintptr_t (*ptrfn_i)(int32_t);
typedef int32_t (*intfn_i)(int32_t);
typedef int64_t (*i64fn_i)(int32_t);
typedef void (*regsetfn)(int32_t, int64_t);
typedef void (*memsetfn)(uint64_t);
typedef int32_t (*memaddfn)(int32_t, int32_t, uint64_t);
typedef void (*memremfn)(int32_t, int32_t, uint64_t);
static trace_set_fn g_TraceSetEnabled;
static i32fn g_TraceLines, g_TraceUsed, g_TraceOverflow, g_RegCount, g_MemReplaceable;
static ptrfn g_TraceBuffer, g_TraceHeader, g_RegRoles, g_MemScopes, g_MemPc;
static void (*g_TraceClear)(void);
static ptrfn_i g_RegName;
static intfn_i g_RegBits;
static i64fn_i g_RegValue;
static regsetfn g_RegSet;
static memsetfn g_MemSet;
static memaddfn g_MemAdd;
static memremfn g_MemRemove;
static void core_trace_set_enabled(int32_t on) { g_TraceSetEnabled(on); }
static int32_t core_trace_lines(void) { return g_TraceLines(); }
static const char *core_trace_buffer(void) { return (const char *)(uintptr_t)g_TraceBuffer(); }
static int32_t core_trace_used(void) { return g_TraceUsed(); }
static void core_trace_clear(void) { g_TraceClear(); }
static int32_t core_trace_overflow(void) { return g_TraceOverflow(); }
static const char *core_trace_header(void) { return (const char *)(uintptr_t)g_TraceHeader(); }
static const char *core_reg_roles(void) { return (const char *)(uintptr_t)g_RegRoles(); }
static int32_t core_reg_count(void) { return g_RegCount(); }
static const char *core_reg_name(int32_t i) { return (const char *)(uintptr_t)g_RegName(i); }
static int32_t core_reg_bits(int32_t i) { return g_RegBits(i); }
static int64_t core_reg_value(int32_t i) { return g_RegValue(i); }
static void core_reg_set(int32_t i, int64_t v) { g_RegSet(i, v); }
static const char *core_memcb_scopes(void) { return (const char *)(uintptr_t)g_MemScopes(); }
static void core_memcb_set(uint64_t fn) { g_MemSet(fn); }
static int32_t core_memcb_add(int32_t kind, int32_t scope, uint64_t address) { return g_MemAdd(kind, scope, address); }
static void core_memcb_remove(int32_t kind, int32_t scope, uint64_t address) { g_MemRemove(kind, scope, address); }
static int32_t core_memcb_replaceable(void) { return g_MemReplaceable(); }
static const uint64_t *core_memcb_pc(void) { return (const uint64_t *)(uintptr_t)g_MemPc(); }

/* the memory callbacks: the guest calls slot 4 (as the engine hands it
 * over), which lands in this host function and counts the hit */
static uint64_t g_memcbAddr;
static uintptr_t MB_GUEST_ABI wbx_memcb_dispatch(uintptr_t kind, uintptr_t scope, uintptr_t address,
                                                uintptr_t value, uintptr_t size, uintptr_t replacement)
{
	return harness_memcb_dispatch(kind, scope, address, value, size, replacement);
}
static uint64_t core_memcb_addr(void) { return g_memcbAddr; }

/* text mounted as a file; the buffers live as long as the process */
static membuf g_texts[4];
static int g_ntexts;
static void mount_text(const char *name, const char *text)
{
	membuf *m = &g_texts[g_ntexts++];
	m->b = (uint8_t *)strdup(text);
	m->len = m->cap = strlen(text);
	m->pos = 0;
	mb_return r;
	wbx_mount_file(g_host, name, mem_read, (uintptr_t)m, false, &r);
	if (r.error_message[0]) {
		fprintf(stderr, "run-wbx: %s: %s\n", name, (const char *)r.error_message);
		exit(2);
	}
}

int main(int argc, char **argv)
{
	if (argc < 3) {
		fprintf(stderr, "usage: run-wbx <core.wbx> <program> [options]\n");
		return 2;
	}
	struct harness_opts o;
	if (!harness_parse(argc, argv, 3, &o))
		return 2;
	FILE *f = fopen(argv[1], "rb");
	if (!f) {
		fprintf(stderr, "run-wbx: cannot open %s\n", argv[1]);
		return 2;
	}
	/* sbrk, sealed, invisible, plain, mmap: as waterbox.config says */
	mb_memory_layout_template layout = {
		.sbrk_size = 64u << 20, .sealed_size = 4u << 20, .invis_size = 8u << 20,
		.plain_size = 4u << 20, .mmap_size = 128u << 20,
	};
	freader fr = { f };
	mb_return r;
	wbx_create_host(&layout, "core.wbx", file_read, (uintptr_t)&fr, &r);
	fclose(f);
	if (r.error_message[0]) {
		fprintf(stderr, "run-wbx: create_host: %s\n", (const char *)r.error_message);
		return 2;
	}
	g_host = (mb_host *)r.data;

	const int none = !strcmp(argv[2], "-");
	const char *base = strrchr(argv[2], '/');
	base = base ? base + 1 : argv[2];
	if (!none) {
		wbx_mount_file_path(g_host, base, argv[2], &r);
		if (r.error_message[0]) {
			fprintf(stderr, "run-wbx: %s: %s\n", argv[2], (const char *)r.error_message);
			return 2;
		}
		mount_text("rom.name", base);
	}
	/* the machines' ROMs, each under its own name, as the frontend mounts
	 * the firmware a project names */
	if (o.roms) {
		DIR *d = opendir(o.roms);
		struct dirent *e;
		if (!d) {
			fprintf(stderr, "run-wbx: no such folder of ROMs: %s\n", o.roms);
			return 2;
		}
		while ((e = readdir(d)) != NULL) {
			const size_t n = strlen(e->d_name);
			char from[PATH_MAX * 2];
			if (n < 5 || strcmp(e->d_name + n - 4, ".rom"))
				continue;
			snprintf(from, sizeof from, "%s/%s", o.roms, e->d_name);
			/* a name of the mount's own: the directory entry is reused */
			wbx_mount_file_path(g_host, strdup(e->d_name), strdup(from), &r);
			if (r.error_message[0]) {
				fprintf(stderr, "run-wbx: %s: %s\n", from, (const char *)r.error_message);
				return 2;
			}
		}
		closedir(d);
	}
	mount_text("settings", o.settings_json);

	wbx_activate_host(g_host, &r);
	if (r.error_message[0]) {
		fprintf(stderr, "run-wbx: activate: %s\n", (const char *)r.error_message);
		return 2;
	}

	/* the guest-callable address of the memory callback slot (4, as the
	 * engine uses it), for the harness's watch dispatch */
	{
		mb_return cr;
		wbx_get_callback_addr(g_host, wbx_memcb_dispatch, 4, &cr);
		g_memcbAddr = cr.error_message[0] ? 0 : cr.data;
		if (!g_memcbAddr && (o.memacts || o.memreplaces || o.memcb_scopes)) {
			fprintf(stderr, "run-wbx: the sandbox would not take the memory callback\n");
			return 2;
		}
	}
	g_TraceSetEnabled = (trace_set_fn)(uintptr_t)opt_proc("TraceSetEnabled");
	g_TraceLines = (i32fn)(uintptr_t)opt_proc("TraceGetLineCount");
	g_TraceBuffer = (ptrfn)(uintptr_t)opt_proc("TraceGetBuffer");
	g_TraceUsed = (i32fn)(uintptr_t)opt_proc("TraceGetUsedBytes");
	g_TraceClear = (void (*)(void))(uintptr_t)opt_proc("TraceClear");
	g_TraceOverflow = (i32fn)(uintptr_t)opt_proc("TraceGetOverflow");
	g_TraceHeader = (ptrfn)(uintptr_t)opt_proc("TraceGetHeader");
	g_RegRoles = (ptrfn)(uintptr_t)opt_proc("GetRegisterRoles");
	g_RegCount = (i32fn)(uintptr_t)opt_proc("GetRegisterCount");
	g_RegName = (ptrfn_i)(uintptr_t)opt_proc("GetRegisterName");
	g_RegBits = (intfn_i)(uintptr_t)opt_proc("GetRegisterBits");
	g_RegValue = (i64fn_i)(uintptr_t)opt_proc("GetRegisterValue");
	g_RegSet = (regsetfn)(uintptr_t)opt_proc("SetRegisterValue");
	g_MemScopes = (ptrfn)(uintptr_t)opt_proc("GetMemoryCallbackScopes");
	g_MemSet = (memsetfn)(uintptr_t)opt_proc("SetMemoryCallback");
	g_MemAdd = (memaddfn)(uintptr_t)opt_proc("AddMemoryWatch");
	g_MemRemove = (memremfn)(uintptr_t)opt_proc("RemoveMemoryWatch");
	g_MemReplaceable = (i32fn)(uintptr_t)opt_proc("GetMemoryCallbackReplaceable");
	g_MemPc = (ptrfn)(uintptr_t)opt_proc("GetMemoryCallbackPc");

	/* on Linux the guest's calling convention is the host's: the exports are
	 * called as plain functions */
	const struct harness_core core = {
		(int (*)(void))proc("Init"),
		(const char *(*)(void))proc("GetLoadError"),
		(void (*)(uint64_t))proc("FrameAdvance"),
		(int (*)(void))proc("InputWasRead"),
		(int16_t *(*)(void))proc("GetAudio"),
		(int (*)(void))proc("GetAudioSampleCount"),
		(uint32_t *(*)(void))proc("GetVideoBgra"),
		(int (*)(void))proc("GetVideoWidth"),
		(int (*)(void))proc("GetVideoHeight"),
		(int (*)(void))proc("GetVsyncNumerator"),
		(uint8_t *(*)(int))proc("GetMemoryDomainPtr"),
		(int64_t (*)(int))proc("GetMemoryDomainSize"),
		(int (*)(void))proc("GetVsyncDenominator"),
		(const char *(*)(void))proc("DebugMachine"),
		(uint32_t (*)(void))proc("GetTstates"),
		(int (*)(void))proc("DebugTapePlaying"),
		NULL, NULL,
		do_seal, do_save, do_load,
		g_TraceSetEnabled ? core_trace_set_enabled : NULL,
		g_TraceLines ? core_trace_lines : NULL,
		g_TraceBuffer ? core_trace_buffer : NULL,
		g_TraceUsed ? core_trace_used : NULL,
		g_TraceClear ? core_trace_clear : NULL,
		g_TraceOverflow ? core_trace_overflow : NULL,
		g_TraceHeader ? core_trace_header : NULL,
		g_RegRoles ? core_reg_roles : NULL,
		g_RegCount ? core_reg_count : NULL,
		g_RegName ? core_reg_name : NULL,
		g_RegBits ? core_reg_bits : NULL,
		g_RegValue ? core_reg_value : NULL,
		g_RegSet ? core_reg_set : NULL,
		g_MemScopes ? core_memcb_scopes : NULL,
		g_MemSet ? core_memcb_set : NULL,
		g_MemAdd ? core_memcb_add : NULL,
		g_MemRemove ? core_memcb_remove : NULL,
		g_MemReplaceable ? core_memcb_replaceable : NULL,
		g_memcbAddr ? core_memcb_addr : NULL,
		g_MemPc ? core_memcb_pc : NULL,
	};
	const int result = harness_run(&core, &o);
	fflush(stdout);
	fflush(stderr);
	return result;
}
