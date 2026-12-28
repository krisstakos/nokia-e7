#include <time.h>
/*
 * Half-Life E7 workload profile: a headless stand-in for qt/main.cpp.
 *
 * Runs the engine and game exactly as built for the phone (same sources,
 * __SYMBIAN32__, ARMv6+VFP) under qemu-arm -cpu arm1136 with the counting
 * plugin (sources/PaperBoat/e7/prof/e7insn_mt.c). The clock is virtual: every
 * hl_frame() is one 30 fps frame, so the work per frame matches a phone that
 * holds 30 fps. Audio is drained at 44.1 kHz like the Qt pump.
 *
 *   hlprof <frames per map> <frames.csv> <map> [map...]
 *
 * Renderer: HLPROF_REF (default gles3compat = ref_gl on ES 2.0 via gl2_shim,
 * with gl_stub.c as the driver; or soft). HLPROF_EXEC: console commands run
 * before the first map, e.g. "gl_vbo 1".
 *
 * For each map: "map X", run until the level is active (loading frames are
 * tagged state 0), then <frames> frames in god mode while the view turns
 * (+right), so the renderer sees the level from every direction.
 *
 * Marker functions (their entry addresses go to the plugin, see run.sh):
 *   0 frame end    1/2 server (Host_ServerFrame)    3/4 world (V_RenderView)
 *   5/6 2D: HUD, menus, touch overlay, console, and the end of the frame (V_PostRender)
 *   7/8 sound mixing (SND_UpdateSound)    9/10 present (the GLES upload copy)
 * The rest of a frame is the client: client.dll frame, prediction, entities.
 */
#include "common.h"
#include "client.h"
#include "sound.h"
#include "e7_host.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>

#define NOINLINE __attribute__(( noinline, used ))
#define MARK( n ) NOINLINE void e7prof_mark_##n( void ) { __asm__ volatile( "" ); }
MARK( frame )
MARK( sv_begin ) MARK( sv_end )
MARK( world_begin ) MARK( world_end )
MARK( post_begin ) MARK( post_end )
MARK( snd_begin ) MARK( snd_end )
MARK( present_begin ) MARK( present_end )
/* per-function counting (hot.csv) only over the level frames */
MARK( hot_on ) MARK( hot_off )

/* ---- section wrappers (ld --wrap: calls from other objects come here) --- */
void __real_Host_ServerFrame( void );
void __wrap_Host_ServerFrame( void ) { e7prof_mark_sv_begin(); __real_Host_ServerFrame(); e7prof_mark_sv_end(); }
void __real_V_RenderView( void );
void __wrap_V_RenderView( void ) { e7prof_mark_world_begin(); __real_V_RenderView(); e7prof_mark_world_end(); }
void __real_V_PostRender( void );
void __wrap_V_PostRender( void ) { e7prof_mark_post_begin(); __real_V_PostRender(); e7prof_mark_post_end(); }
void __real_SND_UpdateSound( void );
void __wrap_SND_UpdateSound( void ) { e7prof_mark_snd_begin(); __real_SND_UpdateSound(); e7prof_mark_snd_end(); }

/* ---- virtual clock ------------------------------------------------------ */
static double vclock;
double Platform_DoubleTime( void ) { return vclock; }
void Platform_Sleep( int msec ) { (void)msec; }

/* ---- e7_host.h ---------------------------------------------------------- */
static unsigned short texcopy[1280 * 720];
static int presents;

void e7host_get_size( int *w, int *h ) { *w = 640; *h = 360; }
void e7host_present( const unsigned short *px, int w, int h, int stride )
{
	/* the phone's glTexSubImage2D copies the frame (raw ref_soft pixels) into the driver */
	int y;
	e7prof_mark_present_begin();
	for( y = 0; y < h; y++ )
		memcpy( texcopy + y * w, px + y * stride, w * 2 );
	presents++;
	e7prof_mark_present_end();
}
const char *e7host_user_path( void ) { return "."; }
void e7host_listdir( const char *path, void (*add)( void *ctx, const char *name ), void *ctx )
{
	DIR *dir = opendir( path );
	struct dirent *e;
	if( !dir ) return;
	while(( e = readdir( dir )))
		if( strcmp( e->d_name, "." ) && strcmp( e->d_name, ".." ))
			add( ctx, e->d_name );
	closedir( dir );
}
void e7host_gl_owner( int engine_draws ) { (void)engine_draws; }
void e7host_gl_swap( void ) { presents++; }
int e7host_gl_samples( void ) { return 0; }

/* gl_stub.c */
extern struct e7gl_stats { unsigned calls, draws, verts, tex_bytes, buf_bytes, textures; } e7gl;
unsigned long long e7_now_us( void )
{
	struct timespec ts;
	clock_gettime( CLOCK_MONOTONIC, &ts );
	return (unsigned long long)ts.tv_sec * 1000000u + ts.tv_nsec / 1000;
}
void e7host_fatal( const char *msg ) { fprintf( stderr, "FATAL: %s\n", msg ); exit( 2 ); }
void e7host_quit( void ) { }
int e7host_audio_open( int rate ) { (void)rate; return 1; }
void e7host_audio_close( void ) { }
void e7host_vibrate( int msec ) { (void)msec; }
void e7host_text_input( int enable ) { (void)enable; }

/* ---- driver ------------------------------------------------------------- */
static FILE *csv;
static int frameno;

static void step( const char *map, int state )
{
	static char audio[44100 / 30 * 4 + 64];
	struct e7gl_stats g0 = e7gl;
	vclock += 1.0 / 30.0;
	presents = 0;
	hl_frame();
	e7_audio_pull( audio, ( 44100 / 30 ) * 4 );
	e7prof_mark_frame();
	fprintf( csv, "%d,%s,%d,%d,%u,%u,%u,%u,%u\n", frameno++, map, state, presents,
		e7gl.calls - g0.calls, e7gl.draws - g0.draws, e7gl.verts - g0.verts,
		e7gl.tex_bytes - g0.tex_bytes, e7gl.buf_bytes - g0.buf_bytes );
}

static int level_active( void )
{
	return cls.state == ca_active && cls.signon == SIGNONS && !cls.changelevel && !cls.changedemo;
}

int main( int argc, char **argv )
{
	static char a0[] = "hlprof", a1[] = "-game", a2[] = "valve", a3[] = "-ref", a5[] = "-minshaders";
	static char *args[] = { a0, a1, a2, a3, NULL, a5, NULL };
	int frames, m, i;

	if( argc < 4 )
	{
		fprintf( stderr, "usage: hlprof <frames per map> <frames.csv> <map> [map...]\n" );
		return 1;
	}
	frames = atoi( argv[1] );
	csv = fopen( argv[2], "w" );
	if( !csv ) return 1;
	fprintf( csv, "frame,map,state,presents,glcalls,draws,verts,texbytes,bufbytes\n" );
	setvbuf( csv, NULL, _IOLBF, 0 );

	args[4] = getenv( "HLPROF_REF" ) ? getenv( "HLPROF_REF" ) : "gles3compat";
	if( hl_init( ".", 6, args ) != 0 )
		return 2;
	fprintf( stderr, "renderer: %s\n", Cvar_VariableString( "r_refdll_loaded" ));
	if( getenv( "HLPROF_EXEC" ))
		Cbuf_AddTextf( "%s\n", getenv( "HLPROF_EXEC" ));

	/* menu up, a few frames */
	for( i = 0; i < 30; i++ )
		step( "menu", 2 );

	/* HLPROF_CMD="menu_vidmodes": smoke-test a menu or command, then quit */
	if( getenv( "HLPROF_CMD" ))
	{
		Cbuf_AddTextf( "%s\n", getenv( "HLPROF_CMD" ));
		for( i = 0; i < 30; i++ )
			step( "cmd", 2 );
		fprintf( stderr, "HLPROF_CMD survived 30 frames\n" );
		fclose( csv );
		exit( 0 );
	}

	for( m = 3; m < argc; m++ )
	{
		const char *map = argv[m];
		int load = 0;

		Cbuf_AddTextf( "-right\nmap %s\n", map );
		if( getenv( "HLPROF_HOTLOAD" )) e7prof_mark_hot_on();   /* hot.csv = level loading */
		step( map, 0 );
		while( !level_active() && load < 3000 )
		{
			step( map, 0 );
			load++;
		}
		if( !level_active() )
		{
			fprintf( stderr, "%s did not load\n", map );
			continue;
		}
		if( getenv( "HLPROF_HOTLOAD" )) e7prof_mark_hot_off();
		Cbuf_AddText( "sv_cheats 1\ngod\nnotarget\ncl_yawspeed 45\n+right\n" );
		if( !getenv( "HLPROF_HOTLOAD" )) e7prof_mark_hot_on();
		{
			extern int gl_hist_on;
			extern void gl_hist_dump( FILE *f, int frames );
			for( i = 0; i < frames; i++ )
			{
				gl_hist_on = i >= frames / 2;
				step( map, 1 );
			}
			gl_hist_on = 0;
			fprintf( stderr, "%s GL calls per frame (2nd half):\n", map );
			gl_hist_dump( stderr, frames - frames / 2 );
		}
		if( !getenv( "HLPROF_HOTLOAD" )) e7prof_mark_hot_off();
		fprintf( stderr, "%s: %d loading frames, %d level frames; sound %s, %d samples mixed\n", map, load, frames,
			snd.initialized ? snd.backend_name : "off", snd.paintedtime );
	}
	fclose( csv );
	exit( 0 );
}
