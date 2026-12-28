/*
 * glimp_e7.c -- ref_gl's system half for the E7. The GLES2 context belongs to
 * the Qt frontend; this only sets the virtual size and swaps through the host.
 */
#include "../ref_gl/gl_local.h"
#include "e7_host.h"

extern int  E7GL_Init (void);
extern void E7GL_Shutdown (void);
extern void E7GL_Flush (void);
extern void E7GL_Restore (void);
extern void E7GL_SetScale (float sx, float sy);

int GLimp_Init (void *hinstance, void *hWnd)
{
	return E7GL_Init ();
}

void GLimp_Shutdown (void)
{
	E7GL_Shutdown ();
}

int GLimp_SetMode (int *pwidth, int *pheight, int mode, qboolean fullscreen)
{
	int winw, winh;

	ri.Con_Printf (PRINT_ALL, "setting mode %d:", mode);
	if (!ri.Vid_GetModeInfo (pwidth, pheight, mode))
	{
		ri.Con_Printf (PRINT_ALL, " invalid mode\n");
		return rserr_invalid_mode;
	}
	ri.Con_Printf (PRINT_ALL, " %d %d\n", *pwidth, *pheight);
	e7host_get_size (&winw, &winh);
	E7GL_SetScale ((float) winw / *pwidth, (float) winh / *pheight);
	ri.Vid_NewWindow (*pwidth, *pheight);
	gl_state.fullscreen = true;
	return rserr_ok;
}

void GLimp_BeginFrame (float camera_separation)
{
	E7GL_Restore ();
}

void GLimp_EndFrame (void)
{
	E7GL_Flush ();
	e7host_gl_swap ();
}

void GLimp_AppActivate (qboolean active) { }
void GLimp_EnableLogging (qboolean enable) { }
void GLimp_LogNewFrame (void) { }
