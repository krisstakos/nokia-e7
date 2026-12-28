/*
 * swimp_e7.c -- ref_soft's system-dependent half for the E7.
 * The software renderer draws into an 8-bit buffer; at the end of the frame the
 * palette is applied here and the RGB565 result goes to the Qt frontend.
 */
#include "../ref_soft/r_local.h"
#include "e7_host.h"

static unsigned short	pal565[256];
static unsigned short	*frame565;
static int				frame_w, frame_h;

void SWimp_BeginFrame (float camera_separation)
{
}

/*
** SWimp_EndFrame: 8-bit -> RGB565, then hand it to the frontend
*/
void SWimp_EndFrame (void)
{
	int x, y;
	unsigned short *dst = frame565;

	if (!dst || !vid.buffer)
		return;
	for (y = 0; y < vid.height; y++)
	{
		const unsigned char *src = vid.buffer + y * vid.rowbytes;
		for (x = 0; x < vid.width; x++)
			*dst++ = pal565[src[x]];
	}
	e7host_present (frame565, frame_w, frame_h);
}

int SWimp_Init (void *hInstance, void *wndProc)
{
	return true;
}

/* palette: 256 x (R,G,B,pad); NULL = keep the current one */
void SWimp_SetPalette (const unsigned char *palette)
{
	int i;

	if (!palette)
		palette = (const unsigned char *) sw_state.currentpalette;
	for (i = 0; i < 256; i++)
		pal565[i] = ((palette[i*4+0] >> 3) << 11) | ((palette[i*4+1] >> 2) << 5) | (palette[i*4+2] >> 3);
}

void SWimp_Shutdown (void)
{
	if (vid.buffer)
		free (vid.buffer);
	vid.buffer = NULL;
	free (frame565);
	frame565 = NULL;
}

rserr_t SWimp_SetMode (int *pwidth, int *pheight, int mode, qboolean fullscreen)
{
	ri.Con_Printf (PRINT_ALL, "setting mode %d:", mode);

	if (!ri.Vid_GetModeInfo (pwidth, pheight, mode))
	{
		ri.Con_Printf (PRINT_ALL, " invalid mode\n");
		return rserr_invalid_mode;
	}
	ri.Con_Printf (PRINT_ALL, " %d %d\n", *pwidth, *pheight);

	if (vid.buffer)
		free (vid.buffer);
	free (frame565);
	frame_w = vid.width = *pwidth;
	frame_h = vid.height = *pheight;
	vid.rowbytes = vid.width;
	vid.buffer = malloc (vid.rowbytes * vid.height);
	frame565 = malloc (frame_w * frame_h * 2);
	if (!vid.buffer || !frame565)
		return rserr_invalid_mode;
	memset (vid.buffer, 0, vid.rowbytes * vid.height);

	ri.Vid_NewWindow (vid.width, vid.height);
	R_GammaCorrectAndSetPalette ((const unsigned char *) d_8to24table);
	return rserr_ok;
}

void SWimp_AppActivate (qboolean active)
{
}
