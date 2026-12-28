/* Video for the Nokia E7, two renderers:
 *  - ref_gles3compat (ref_gl + gl2_shim, default): draws with OpenGL ES 2.0 in
 *    the Qt frontend's context, which is current on the engine thread (the
 *    GUI thread); the static-GL setup is modelled on platform/ps4/vid_gnm.c.
 *  - ref_soft: renders into a RAM buffer that the frontend uploads; modelled
 *    on platform/linux/vid_fbdev.c. */
#include "platform/platform.h"
#if XASH_VIDEO == VIDEO_E7
#include "input.h"
#include "client.h"
#include "filesystem.h"
#include "vid_common.h"
#include "e7_host.h"

static struct
{
	unsigned short *buf;
	int w, h;
} fb;

void Platform_Minimize_f( void ) { }
void GL_SwapBuffers( void ) { e7host_gl_swap(); }
void GL_UpdateSwapInterval( void ) { ClearBits( gl_vsync.flags, FCVAR_CHANGED ); }
/* the frontend's context is fixed: RGB565, 16-bit depth (qt/main.cpp main) */
int  GL_SetAttribute( int attr, int val ) { return 0; }
int  GL_GetAttribute( int attr, int *val )
{
	switch( attr )
	{
	case REF_GL_RED_SIZE:   *val = 5; return 0;
	case REF_GL_GREEN_SIZE: *val = 6; return 0;
	case REF_GL_BLUE_SIZE:  *val = 5; return 0;
	case REF_GL_DEPTH_SIZE: *val = 16; return 0;
	case REF_GL_CONTEXT_MAJOR_VERSION: *val = 2; return 0;
	case REF_GL_CONTEXT_PROFILE_MASK: *val = REF_GL_CONTEXT_PROFILE_ES; return 0;
	case REF_GL_MULTISAMPLEBUFFERS: *val = e7host_gl_samples() > 0; return 0;
	case REF_GL_MULTISAMPLESAMPLES: *val = e7host_gl_samples(); return 0;
	default: *val = 0; return 0;
	}
}

static void e7_gl_noop( void ) { }

/* ES 2.0 core from the frontend, no-ops for the GL 1.x leftovers, nothing
 * else (see gles2_procs.h) */
void *GL_GetProcAddress( const char *name )
{
#define E7_GLES2( n ) if( !Q_strcmp( name, #n )) return e7host_gl_proc( #n );
#define E7_GL1_NOOP( n ) if( !Q_strcmp( name, #n )) return (void *)e7_gl_noop;
#include "gles2_procs.h"
	return NULL;
}
/* one mode, the screen: the frame always fills it */
int  R_MaxVideoModes( void ) { return 1; }
vidmode_t *R_GetVideoMode( int num )
{
	static char desc[32];
	static vidmode_t mode = { desc, 0, 0 };
	if( num != 0 )
		return NULL;
	e7host_get_size( &mode.width, &mode.height );
	Q_snprintf( desc, sizeof( desc ), "%dx%d (screen)", mode.width, mode.height );
	return &mode;
}
void VID_Info_f( void ) { Con_Printf( "Video: E7 %dx%d\n", fb.w, fb.h ); }
platform_orientation_t Platform_GetDisplayOrientation( void ) { return ORIENTATION_LANDSCAPE; }
ref_window_type_t R_GetWindowHandle( void **handle, ref_window_type_t type ) { return REF_WINDOW_TYPE_NULL; }

qboolean R_Init_Video( ref_graphic_apis_t type )
{
	if( type == REF_SOFTWARE )
	{
		glw_state.software = true;
		e7host_gl_owner( 0 );
	}
	else if( type == REF_GL )
	{
		glw_state.software = false;
		refState.desktopBitsPixel = 16;
		e7host_gl_owner( 1 );
	}
	else
		return false;

	if( !VID_SetMode( ))
		return false;
	if( type == REF_GL )
	{
		const char *(*getstring)( unsigned ) = e7host_gl_proc( "glGetString" );
		Con_Reportf( "GL_EXTENSIONS: %s\n", getstring( 0x1F03 ));
		Con_Printf( "GL surface: %d MSAA samples (gl_msaa_samples %d, applies after a restart)\n",
			e7host_gl_samples( ), (int)Cvar_VariableValue( "gl_msaa_samples" ));
		ref.dllFuncs.GL_InitExtensions();
	}
	host.renderinfo_changed = false;
	return true;
}

void R_Free_Video( void )
{
	if( fb.buf ) Mem_Free( fb.buf );
	fb.buf = NULL;
	ref.dllFuncs.GL_ClearExtensions();
}

qboolean VID_SetMode( void )
{
	return R_ChangeDisplaySettings( 0, 0, WINDOW_MODE_FULLSCREEN ) == rserr_ok;
}

rserr_t R_ChangeDisplaySettings( int width, int height, window_mode_t window_mode )
{
	int render_w, render_h;

	e7host_get_size( &width, &height );
	render_w = width;
	render_h = height;
	Con_Reportf( "%s: forced resolution to %dx%d\n", __func__, width, height );
	VID_SetDisplayTransform( &render_w, &render_h );
	R_SaveVideoMode( width, height, render_w, render_h, false );
	return rserr_ok;
}

qboolean SW_CreateBuffer( int width, int height, uint *stride, uint *bpp, uint *r, uint *g, uint *b )
{
	if( fb.buf ) Mem_Free( fb.buf );
	fb.w = width;
	fb.h = height;
	fb.buf = Mem_Calloc( host.mempool, width * height * 2 );
	if( !fb.buf )
		return false;
	/* bpp 2 with no masks: ref_soft draws its own pixel format straight into
	 * this buffer and the frontend's shader converts it (see qt/main.cpp) */
	*bpp = 2;
	*stride = width;
	*r = *g = *b = 0;
	return true;
}

void *SW_LockBuffer( void )
{
	return fb.buf;
}

void SW_UnlockBuffer( void )
{
	if( fb.buf )
		e7host_present( fb.buf, fb.w, fb.h, fb.w );
}
#endif
