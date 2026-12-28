/*
 * glimp_e7.c -- the renderer's system half for the E7. The GLES2 context
 * belongs to the Qt frontend; this fills glConfig, installs the GL shim and
 * swaps through the host (which draws the touch overlay first).
 */
#include "../renderer/tr_local.h"
#include "e7_host.h"

extern int  E7GL_Init (void);
extern void E7GL_Shutdown (void);
extern void E7GL_Flush (void);

void GLimp_Init (void)
{
	int w, h;

	ri.Printf (PRINT_ALL, "Initializing E7 GLES2 renderer\n");
	if (!QGL_Init (NULL) || !E7GL_Init ())
		ri.Error (ERR_FATAL, "GLimp_Init: GLES2 shim failed");

	e7host_get_size (&w, &h);
	glConfig.vidWidth = w;
	glConfig.vidHeight = h;
	glConfig.windowAspect = (float) w / h;
	glConfig.colorBits = 16;
	glConfig.depthBits = 24;
	glConfig.stencilBits = 8;
	glConfig.isFullscreen = qtrue;
	glConfig.displayFrequency = 60;
	glConfig.driverType = GLDRV_ICD;
	glConfig.hardwareType = GLHW_GENERIC;
	glConfig.deviceSupportsGamma = qfalse;
	glConfig.textureCompression = TC_NONE;
	glConfig.stereoEnabled = qfalse;
	glConfig.smpActive = qfalse;

	Q_strncpyz (glConfig.vendor_string, (const char *) qglGetString (GL_VENDOR), sizeof(glConfig.vendor_string));
	Q_strncpyz (glConfig.renderer_string, (const char *) qglGetString (GL_RENDERER), sizeof(glConfig.renderer_string));
	Q_strncpyz (glConfig.version_string, (const char *) qglGetString (GL_VERSION), sizeof(glConfig.version_string));
	Q_strncpyz (glConfig.extensions_string, (const char *) qglGetString (GL_EXTENSIONS), sizeof(glConfig.extensions_string));

	/* the shim does two texture units with modulate/add, and "compiled" arrays */
	glConfig.maxActiveTextures = r_ext_multitexture->integer ? 2 : 1;
	glConfig.textureEnvAddAvailable = r_ext_texture_env_add->integer ? qtrue : qfalse;
	if (!r_ext_multitexture->integer)
	{
		qglMultiTexCoord2fARB = NULL;
		qglActiveTextureARB = NULL;
		qglClientActiveTextureARB = NULL;
	}
	if (!r_ext_compiled_vertex_array->integer)
	{
		qglLockArraysEXT = NULL;
		qglUnlockArraysEXT = NULL;
	}
	ri.Cvar_Set ("r_lastValidRenderer", glConfig.renderer_string);
}

void GLimp_Shutdown (void)
{
	E7GL_Shutdown ();
	memset (&glConfig, 0, sizeof(glConfig));
	memset (&glState, 0, sizeof(glState));
}

/* the frontend drew its overlay (and maybe its menu) with its own GL state:
   re-apply everything the renderer's state cache believes is set */
static void E7_ResyncState (void)
{
	unsigned bits = glState.glStateBits;
	int cull = glState.faceCulling;

	glState.glStateBits = ~bits;
	GL_State (bits);
	glState.faceCulling = -1;
	GL_Cull (cull);
	qglEnable (GL_SCISSOR_TEST);
	qglColorMask (GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
}

void GLimp_EndFrame (void)
{
	E7GL_Flush ();
	e7host_gl_swap ();
	E7_ResyncState ();
}

void GLimp_SetGamma (unsigned char red[256], unsigned char green[256], unsigned char blue[256]) { }
void GLimp_LogComment (char *comment) { }
void GLimp_EnableLogging (qboolean enable) { }

/* no render thread (r_smp 0) */
qboolean GLimp_SpawnRenderThread (void (*function) (void)) { return qfalse; }
void *GLimp_RendererSleep (void) { return NULL; }
void GLimp_FrontEndSleep (void) { }
void GLimp_WakeRenderer (void *data) { }
