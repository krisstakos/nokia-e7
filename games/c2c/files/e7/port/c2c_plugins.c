/* Statically linked "plugins" for the c2c PCSX core.
 *
 * srcemu loads its GPU/SPU/PAD plugins and src/pcsx.c loads psx.dll by name
 * (SysLoadSym / SDL_LoadFunction); here both resolve through one symbol table.
 * GPU = PCSX-ReARMed gpulib + gpu_unai, SPU = dfsound, PAD = the frontend.
 * The signatures of srcemu's plugin API differ slightly from ReARMed's
 * (cycle arguments etc.), hence the c2c_* shims.
 *
 * Deliberately includes neither srcemu/plugins.h nor the ReARMed headers:
 * both declare GPUinit & co. with conflicting types.
 */
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "c2c_port.h"
#include "c2c_hwgpu.h"
#ifdef __SYMBIAN32__
#include "../../../../common/e7pad/e7pad.h"
#endif

typedef uint32_t u32;

extern struct { u32 r[34]; u32 cp0[32]; u32 cp2d[32]; u32 cp2c[32]; u32 pc, code, cycle; } psxRegs;
#define C2C_NOW (psxRegs.cycle)
extern u32 c2c_cycle_target;
#define C2C_FORCE_CHECK() (c2c_cycle_target = psxRegs.cycle)

/* E7 workload profile (e7/prof/run.sh): the qemu plugin snapshots its counters
   when these (defined by the profiling frontend) run */
#ifdef C2C_PROF
extern void e7prof_mark_gpu_begin(void), e7prof_mark_gpu_end(void);
extern void e7prof_mark_spu_begin(void), e7prof_mark_spu_end(void);
#define PROF(m) e7prof_mark_##m()
#else
#define PROF(m)
#endif

c2c_options_t c2c_options = { 0, 0, 1, 1, 1, 1, 0 };
volatile uint32_t c2c_frame_counter;
int c2c_gte_widescreen;   /* srcemu/gte.c projection squeeze */

/* ------------------------------------------------------------- gpulib */

#include "frontend/plugin_lib.h"

extern long GPUinit(void);
extern long GPUshutdown(void);
extern long GPUopen(unsigned long *disp, char *cap, char *cfg);
extern long GPUclose(void);
extern void GPUwriteStatus(uint32_t data);
extern void GPUwriteData(uint32_t data);
extern void GPUwriteDataMem(uint32_t *mem, int count);
extern uint32_t GPUreadData(void);
extern void GPUreadDataMem(uint32_t *mem, int count);
extern uint32_t GPUreadStatus(void);
extern long GPUdmaChain(uint32_t *rambase, uint32_t start_addr, uint32_t *progress_addr, int32_t *cycles_last_cmd);
extern void GPUvBlank(int is_vblank, int lcf);
extern void GPUrearmedCallbacks(const struct rearmed_cbs *cbs);

static unsigned int gpu_frame_count, gpu_hcnt;
struct rearmed_cbs pl_rearmed_cbs;

static int vout_open(void) { return 0; }
static void vout_close(void) {}
static void vout_set_mode(int w, int h, int raw_w, int raw_h, int bpp) {}
/* gpulib allocates VRAM through the frontend (mmap on Linux): plain heap here */
static void *c2c_vram_alloc(unsigned int size) { return calloc(size, 1); }
static void c2c_vram_free(void *ptr, unsigned int size) { free(ptr); }
static void vout_flip(const void *vram, int vram_offset, int bgr24, int x, int y, int w, int h, int dims_changed)
{
	if (c2c_hw_active()) {
		/* drawn by the GL thread; 24-bit (movie) and blank frames still
		   come from the CPU copy of VRAM */
		c2c_hw_end_frame(vram_offset, w, h, bgr24, !vram);
		if (vram && !bgr24) {
			pl_rearmed_cbs.flip_cnt++;
			return;
		}
	}
	if (!vram)
		c2c_port_frame(NULL, w, h, bgr24);
	else
		c2c_port_frame((const uint16_t *)((const uint8_t *)vram + vram_offset), w, h, bgr24);
	pl_rearmed_cbs.flip_cnt++;
}

static void c2c_gpu_config(void)
{
	struct rearmed_cbs *cbs = &pl_rearmed_cbs;
	cbs->pl_vout_open = vout_open;
	cbs->pl_vout_set_mode = vout_set_mode;
	cbs->pl_vout_flip = vout_flip;
	cbs->pl_vout_close = vout_close;
	cbs->mmap = c2c_vram_alloc;
	cbs->munmap = c2c_vram_free;
	cbs->gpu_frame_count = &gpu_frame_count;
	cbs->gpu_hcnt = &gpu_hcnt;
	cbs->frameskip = c2c_options.frameskip;
	cbs->only_16bpp = 1;
	cbs->dithering = c2c_options.dithering;
	cbs->scale_hires = 0;
	cbs->gpu_neon.allow_interlace = 0;
	cbs->gpu_unai.lighting = c2c_options.unai_lighting;
	cbs->gpu_unai.fast_lighting = 1;
	cbs->gpu_unai.blending = c2c_options.unai_blending;
	cbs->screen_centering_type = C_INGAME;
	cbs->screen_centering_type_default = C_INGAME;
	GPUrearmedCallbacks(cbs);
}

static long c2c_GPUinit(void)
{
	long r = GPUinit();
	c2c_gpu_config();
	return r;
}

static long c2c_GPUopen(void *hwnd) { return GPUopen(NULL, NULL, NULL); }

static long c2c_GPUdmaChain(uint32_t *base, uint32_t addr)
{
	int32_t last = 0;
	long r;
	PROF(gpu_begin);
	r = GPUdmaChain(base, addr, NULL, &last);
	PROF(gpu_end);
	return r;
}

static void c2c_GPUwriteDataMem(uint32_t *mem, int count)
{
	PROF(gpu_begin);
	GPUwriteDataMem(mem, count);
	PROF(gpu_end);
}

static long c2c_GPUfreeze(uint32_t type, void *data) { return 0; }
static void c2c_GPUvBlank(int val) {}

/* ------------------------------------------------------------- dfsound */

#include "plugins/dfsound/spu_config.h"
#include "plugins/dfsound/out.h"

/* spu_config itself lives in dfsound/spu.c */

struct xa_decode;
extern long SPUinit(void);
extern long SPUshutdown(void);
extern long SPUopen(void);
extern long SPUclose(void);
extern void SPUwriteRegister(unsigned long reg, unsigned short val, unsigned int cycles);
extern unsigned short SPUreadRegister(unsigned long reg, unsigned int cycles);
extern void SPUwriteDMAMem(unsigned short *mem, int size, unsigned int cycles);
extern void SPUreadDMAMem(unsigned short *mem, int size, unsigned int cycles);
extern void SPUplayADPCMchannel(struct xa_decode *xap, unsigned int cycle, int is_start);
extern int SPUplayCDDAchannel(short *pcm, int nbytes, unsigned int cycle, int unused);
extern void SPUasync(unsigned int cycle, unsigned int flags);
extern void SPUregisterCallback(void (*callback)(int));

static long c2c_SPUinit(void)
{
	spu_config.iVolume = 768;
	spu_config.iXAPitch = 0;
	spu_config.iUseReverb = 1;
	spu_config.iUseInterpolation = 1;
	spu_config.iTempo = 0;
	spu_config.iUseThread = 0;
	return SPUinit();
}
static long c2c_SPUopen(void *hwnd) { return SPUopen(); }
static void c2c_SPUwriteRegister(unsigned long reg, unsigned short val) { SPUwriteRegister(reg, val, C2C_NOW); }
static unsigned short c2c_SPUreadRegister(unsigned long reg) { return SPUreadRegister(reg, C2C_NOW); }
static void c2c_SPUwriteDMA(unsigned short v) {}
static unsigned short c2c_SPUreadDMA(void) { return 0; }
static void c2c_SPUwriteDMAMem(unsigned short *mem, int size) { SPUwriteDMAMem(mem, size, C2C_NOW); }
static void c2c_SPUreadDMAMem(unsigned short *mem, int size) { SPUreadDMAMem(mem, size, C2C_NOW); }
static void c2c_SPUplayADPCMchannel(struct xa_decode *xap) { SPUplayADPCMchannel(xap, C2C_NOW, 0); }
static void c2c_SPUplayCDDAchannel(short *pcm, int nbytes) { SPUplayCDDAchannel(pcm, nbytes, C2C_NOW, 0); }
static void c2c_SPUasync(uint32_t cycles)
{
	PROF(spu_begin);
	SPUasync(C2C_NOW, 0);
	PROF(spu_end);
}
static long c2c_SPUfreeze(uint32_t mode, void *data) { return 0; }

static void (*spu_irq_cb)(void);
static void spu_irq(int cycles_after)
{
	if (spu_irq_cb)
		spu_irq_cb();
	C2C_FORCE_CHECK();
}
static void c2c_SPUregisterCallback(void (*cb)(void))
{
	spu_irq_cb = cb;
	SPUregisterCallback(spu_irq);
}

static int out_c2c_init(void) { return 0; }
static void out_c2c_finish(void) {}
static int out_c2c_busy(void) { return 0; }
static void out_c2c_feed(void *data, int bytes)
{
	if (c2c_options.sound)
		c2c_port_audio((const int16_t *)data, bytes / 4);
}
void out_register_c2c(struct out_driver *drv)
{
	drv->name = "c2c";
	drv->init = out_c2c_init;
	drv->finish = out_c2c_finish;
	drv->busy = out_c2c_busy;
	drv->feed = out_c2c_feed;
}

/* ---------------------------------------------------------------- vsync */

static uint16_t pad_state;
volatile int c2c_fskip_advice;

/* srcemu calls GPU_updateLace once per emulated frame (PAL: 50 Hz) */
static void c2c_GPUupdateLace(void)
{
	gpu_frame_count++;
	if (pl_rearmed_cbs.frameskip != c2c_options.frameskip
	    || pl_rearmed_cbs.dithering != c2c_options.dithering
	    || pl_rearmed_cbs.gpu_unai.lighting != c2c_options.unai_lighting
	    || pl_rearmed_cbs.gpu_unai.blending != c2c_options.unai_blending)
		c2c_gpu_config();
	c2c_gte_widescreen = c2c_options.widescreen;
	pl_rearmed_cbs.fskip_advice = c2c_options.frameskip < 0 && c2c_fskip_advice;
	PROF(gpu_begin);
	GPUvBlank(1, 0);          /* flip: frame conversion in the frontend */
	c2c_hw_set_mode(c2c_options.renderer > 0);   /* at the frame boundary */
	PROF(gpu_end);
	PROF(spu_begin);
	SPUasync(C2C_NOW, 1);     /* mixes the frame's audio */
	PROF(spu_end);
	c2c_frame_counter++;
	pad_state = c2c_port_vsync();
}

/* ------------------------------------------------------------------ pad */

typedef struct {
	unsigned char controllerType;
	unsigned short buttonStatus;
	unsigned char rightJoyX, rightJoyY, leftJoyX, leftJoyY;
	unsigned char moveX, moveY;
	unsigned char reserved[91];
} c2c_PadDataS;

static long c2c_PADinit(long flags) { return 0; }
static long c2c_PADshutdown(void) { return 0; }
static long c2c_PADopen(void *hwnd) { return 0; }
static long c2c_PADclose(void) { return 0; }
#ifdef __SYMBIAN32__
extern float e7_pad_steering(float stick);
#endif

static long c2c_PADreadPort1(c2c_PadDataS *pad)
{
	memset(pad, 0, sizeof(*pad));
	pad->controllerType = 4; /* PSE_PAD_TYPE_STANDARD */
	unsigned short buttons = pad_state;
#ifdef __SYMBIAN32__
	static e7pad_state bluetooth;
	e7pad_try_snapshot(&bluetooth, 0);
	if (bluetooth.connected)
	{
		pad->controllerType = 7; /* PSE_PAD_TYPE_ANALOGPAD */
		buttons |= (unsigned short)bluetooth.buttons;
		pad->leftJoyX = (unsigned char)(128 + (int)(e7_pad_steering(bluetooth.axes[E7PAD_LX]) * 127));
		pad->leftJoyY = (unsigned char)(128 + (int)(bluetooth.axes[E7PAD_LY] * 127));
		pad->rightJoyX = (unsigned char)(128 + (int)(bluetooth.axes[E7PAD_RX] * 127));
		pad->rightJoyY = (unsigned char)(128 + (int)(bluetooth.axes[E7PAD_RY] * 127));
	}
#endif
	pad->buttonStatus = (unsigned short)~buttons;
	return 0;
}
static long c2c_PADreadPort2(c2c_PadDataS *pad)
{
	memset(pad, 0, sizeof(*pad));
	pad->controllerType = 4;
	pad->buttonStatus = 0xFFFF;
	return 0;
}

/* --------------------------------------------------------- symbol table */

/* srcemu/system.c "DLL exports" (types do not matter for the table) */
#define PCSX_EXPORTS(X) \
	X(pcsxInit) X(pcsxReadMemory8) X(pcsxReadMemory16) X(pcsxReadMemory32) \
	X(pcsxWriteMemory8) X(pcsxWriteMemory16) X(pcsxWriteMemory32) \
	X(pcsxReadCOPData) X(pcsxWriteCOPData) X(pcsxReadCOPControl) X(pcsxWriteCOPControl) \
	X(pcsxExecuteCOP) X(pcsxSyscall) X(pcsxCycle) X(pcsxRunInterrupts) X(pcsxDisassemble) \
	X(pcsxA0Name) X(pcsxB0Name) X(pcsxC0Name) X(pcsxHLEA0) X(pcsxHLEB0) X(pcsxHLEC0)
#define DECL(n) extern void n(void);
PCSX_EXPORTS(DECL)
#undef DECL

static const struct { const char *name; void *fn; } c2c_syms[] = {
#define ENT(n) { #n, (void *)n },
	PCSX_EXPORTS(ENT)
#undef ENT
	{ "GPUinit", (void *)c2c_GPUinit },
	{ "GPUshutdown", (void *)GPUshutdown },
	{ "GPUopen", (void *)c2c_GPUopen },
	{ "GPUclose", (void *)GPUclose },
	{ "GPUreadData", (void *)GPUreadData },
	{ "GPUreadDataMem", (void *)GPUreadDataMem },
	{ "GPUreadStatus", (void *)GPUreadStatus },
	{ "GPUwriteData", (void *)GPUwriteData },
	{ "GPUwriteDataMem", (void *)c2c_GPUwriteDataMem },
	{ "GPUwriteStatus", (void *)GPUwriteStatus },
	{ "GPUdmaChain", (void *)c2c_GPUdmaChain },
	{ "GPUupdateLace", (void *)c2c_GPUupdateLace },
	{ "GPUfreeze", (void *)c2c_GPUfreeze },
	{ "GPUvBlank", (void *)c2c_GPUvBlank },
	{ "SPUinit", (void *)c2c_SPUinit },
	{ "SPUshutdown", (void *)SPUshutdown },
	{ "SPUopen", (void *)c2c_SPUopen },
	{ "SPUclose", (void *)SPUclose },
	{ "SPUwriteRegister", (void *)c2c_SPUwriteRegister },
	{ "SPUreadRegister", (void *)c2c_SPUreadRegister },
	{ "SPUwriteDMA", (void *)c2c_SPUwriteDMA },
	{ "SPUreadDMA", (void *)c2c_SPUreadDMA },
	{ "SPUwriteDMAMem", (void *)c2c_SPUwriteDMAMem },
	{ "SPUreadDMAMem", (void *)c2c_SPUreadDMAMem },
	{ "SPUplayADPCMchannel", (void *)c2c_SPUplayADPCMchannel },
	{ "SPUplayCDDAchannel", (void *)c2c_SPUplayCDDAchannel },
	{ "SPUfreeze", (void *)c2c_SPUfreeze },
	{ "SPUregisterCallback", (void *)c2c_SPUregisterCallback },
	{ "SPUasync", (void *)c2c_SPUasync },
	{ "PADinit", (void *)c2c_PADinit },
	{ "PADshutdown", (void *)c2c_PADshutdown },
	{ "PADopen", (void *)c2c_PADopen },
	{ "PADclose", (void *)c2c_PADclose },
	{ "PADreadPort1", (void *)c2c_PADreadPort1 },
	{ "PADreadPort2", (void *)c2c_PADreadPort2 },
};

void *c2c_plugin_sym(const char *lib, const char *sym)
{
	unsigned i;
	for (i = 0; i < sizeof(c2c_syms) / sizeof(c2c_syms[0]); i++)
		if (!strcmp(c2c_syms[i].name, sym))
			return c2c_syms[i].fn;
	return NULL;
}
