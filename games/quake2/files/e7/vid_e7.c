/*
 * vid_e7.c -- video glue for the E7: the software refresh (ref_soft) is linked
 * in statically (see the Makefile), so VID_* just wires up its import table.
 * The actual output (SWimp_*) is in swimp_e7.c; there is no window to manage.
 */
#include "../client/client.h"
#include "../client/qmenu.h"

viddef_t	viddef;				/* global video state */
refexport_t	re;
cvar_t		*vid_ref;

refexport_t GetRefAPI (refimport_t rimp);

#define	MAXPRINTMSG	4096
void VID_Printf (int print_level, char *fmt, ...)
{
	va_list		argptr;
	char		msg[MAXPRINTMSG];

	va_start (argptr, fmt);
	vsnprintf (msg, sizeof(msg), fmt, argptr);
	va_end (argptr);

	if (print_level == PRINT_ALL)
		Com_Printf ("%s", msg);
	else
		Com_DPrintf ("%s", msg);
}

void VID_Error (int err_level, char *fmt, ...)
{
	va_list		argptr;
	char		msg[MAXPRINTMSG];

	va_start (argptr, fmt);
	vsnprintf (msg, sizeof(msg), fmt, argptr);
	va_end (argptr);

	Com_Error (err_level, "%s", msg);
}

void VID_NewWindow (int width, int height)
{
	viddef.width = width;
	viddef.height = height;
}

/*
 * The 8-bit render target is scaled to the full screen by the frontend, so any
 * size works; menus want at least 240 lines. Widths are multiples of 8.
 */
typedef struct { const char *description; int width, height; } vidmode_t;
static const vidmode_t vid_modes[] =
{
	{ "400x240",         400, 240 },
	{ "320x240",         320, 240 },
	{ "480x288",         480, 288 },
	{ "640x360 (slow)",  640, 360 },
	{ "320x180 (fast)",  320, 180 },
};
#define VID_NUM_MODES ((int)(sizeof(vid_modes) / sizeof(vid_modes[0])))

qboolean VID_GetModeInfo (int *width, int *height, int mode)
{
	if (mode < 0 || mode >= VID_NUM_MODES)
		return false;
	*width  = vid_modes[mode].width;
	*height = vid_modes[mode].height;
	return true;
}

extern refexport_t GetRefAPI_soft (refimport_t rimp);
extern refexport_t GetRefAPI_gl (refimport_t rimp);

static int vid_loaded;

static int VID_LoadRef (const char *name)
{
	refimport_t	ri;
	int			gl = !strcmp (name, "gl");

	viddef.width = 400;
	viddef.height = 240;

	ri.Cmd_AddCommand = Cmd_AddCommand;
	ri.Cmd_RemoveCommand = Cmd_RemoveCommand;
	ri.Cmd_Argc = Cmd_Argc;
	ri.Cmd_Argv = Cmd_Argv;
	ri.Cmd_ExecuteText = Cbuf_ExecuteText;
	ri.Con_Printf = VID_Printf;
	ri.Sys_Error = VID_Error;
	ri.FS_LoadFile = FS_LoadFile;
	ri.FS_FreeFile = FS_FreeFile;
	ri.FS_Gamedir = FS_Gamedir;
	ri.Vid_NewWindow = VID_NewWindow;
	ri.Cvar_Get = Cvar_Get;
	ri.Cvar_Set = Cvar_Set;
	ri.Cvar_SetValue = Cvar_SetValue;
	ri.Vid_GetModeInfo = VID_GetModeInfo;
	ri.Vid_MenuInit = VID_MenuInit;

	re = gl ? GetRefAPI_gl (ri) : GetRefAPI_soft (ri);
	if (re.api_version != API_VERSION)
		Com_Error (ERR_FATAL, "Re has incompatible api_version");
	if (re.Init (NULL, NULL) == -1)
	{
		if (re.Shutdown)
			re.Shutdown ();
		return 0;
	}
	vid_loaded = 1;
	Com_Printf ("refresh: %s\n", gl ? "GPU (GLES2)" : "software");
	return 1;
}

void VID_Init (void)
{
	vid_ref = Cvar_Get ("vid_ref", "gl", CVAR_ARCHIVE);
	Cvar_Get ("gl_mode", "0", CVAR_ARCHIVE);		/* the table below, not ref_gl's own */
	Cvar_Get ("sw_mode", "0", CVAR_ARCHIVE);
	if (strcmp (vid_ref->string, "gl") && strcmp (vid_ref->string, "soft"))
		Cvar_Set ("vid_ref", "gl");

	if (!VID_LoadRef (vid_ref->string))
	{
		Com_Printf ("GPU renderer failed, using software\n");
		Cvar_Set ("vid_ref", "soft");
		if (!VID_LoadRef ("soft"))
			Com_Error (ERR_FATAL, "Couldn't start refresh");
	}
	vid_ref->modified = false;
}

void VID_Shutdown (void)
{
	if (vid_loaded && re.Shutdown)
		re.Shutdown ();
	vid_loaded = 0;
}

/* renderer switched from the menu: tear down and bring up the other one */
void VID_CheckChanges (void)
{
	while (vid_ref->modified)
	{
		cl.force_refdef = true;
		S_StopAllSounds ();
		cl.refresh_prepped = false;
		cls.disable_screen = true;
		vid_ref->modified = false;

		VID_Shutdown ();
		if (!VID_LoadRef (vid_ref->string))
		{
			Cvar_Set ("vid_ref", "soft");
			vid_ref->modified = false;
			if (!VID_LoadRef ("soft"))
				Com_Error (ERR_FATAL, "Couldn't start refresh");
		}
		cls.disable_screen = false;
	}
}

/*
===============================================================================
VIDEO MENU: resolution (sw_mode), brightness, screen size
===============================================================================
*/
static menuframework_s	s_vid_menu;
static menulist_s		s_mode_list;
static menulist_s		s_ref_list;
static menuslider_s		s_gamma_slider;
static menuslider_s		s_size_slider;

static void ModeCallback (void *s)
{
	Cvar_SetValue ("sw_mode", s_mode_list.curvalue);
	Cvar_SetValue ("gl_mode", s_mode_list.curvalue);
}

static void RefCallback (void *s)
{
	Cvar_Set ("vid_ref", s_ref_list.curvalue ? "soft" : "gl");
}

static void GammaCallback (void *s)
{
	/* slider 5..13 -> vid_gamma 1.3 .. 0.5 (same mapping as the stock menu) */
	Cvar_SetValue ("vid_gamma", (1.3 - (s_gamma_slider.curvalue / 20.0)) );
}

static void SizeCallback (void *s)
{
	Cvar_SetValue ("viewsize", s_size_slider.curvalue * 10);
}

void VID_MenuInit (void)
{
	static const char *names[VID_NUM_MODES + 1];
	int i;

	for (i = 0; i < VID_NUM_MODES; i++)
		names[i] = vid_modes[i].description;
	names[i] = 0;

	s_vid_menu.x = viddef.width * 0.50;
	s_vid_menu.nitems = 0;

	{
		static const char *ref_names[] = { "GPU (GLES2)", "software", 0 };
		s_ref_list.generic.type = MTYPE_SPINCONTROL;
		s_ref_list.generic.name = "renderer";
		s_ref_list.generic.x = 0;
		s_ref_list.generic.y = 0;
		s_ref_list.generic.callback = RefCallback;
		s_ref_list.itemnames = ref_names;
		s_ref_list.curvalue = !strcmp (vid_ref->string, "soft");
	}

	s_mode_list.generic.type = MTYPE_SPINCONTROL;
	s_mode_list.generic.name = "ui size";
	s_mode_list.generic.x = 0;
	s_mode_list.generic.y = 10;
	s_mode_list.generic.callback = ModeCallback;
	s_mode_list.itemnames = names;
	s_mode_list.curvalue = Cvar_VariableValue (!strcmp (vid_ref->string, "gl") ? "gl_mode" : "sw_mode");

	s_gamma_slider.generic.type = MTYPE_SLIDER;
	s_gamma_slider.generic.x = 0;
	s_gamma_slider.generic.y = 30;
	s_gamma_slider.generic.name = "brightness";
	s_gamma_slider.generic.callback = GammaCallback;
	s_gamma_slider.minvalue = 5;
	s_gamma_slider.maxvalue = 13;
	s_gamma_slider.curvalue = (1.3 - Cvar_VariableValue ("vid_gamma")) * 20;

	s_size_slider.generic.type = MTYPE_SLIDER;
	s_size_slider.generic.x = 0;
	s_size_slider.generic.y = 40;
	s_size_slider.generic.name = "screen size";
	s_size_slider.generic.callback = SizeCallback;
	s_size_slider.minvalue = 4;
	s_size_slider.maxvalue = 10;
	s_size_slider.curvalue = Cvar_VariableValue ("viewsize") / 10;

	Menu_AddItem (&s_vid_menu, &s_ref_list);
	Menu_AddItem (&s_vid_menu, &s_mode_list);
	Menu_AddItem (&s_vid_menu, &s_gamma_slider);
	Menu_AddItem (&s_vid_menu, &s_size_slider);
	Menu_Center (&s_vid_menu);
}

void VID_MenuDraw (void)
{
	int w, h;

	/* the resolution changes live: re-centre every frame */
	s_vid_menu.x = viddef.width * 0.50;
	Menu_Center (&s_vid_menu);
	re.DrawGetPicSize (&w, &h, "m_banner_video");
	re.DrawPic (viddef.width / 2 - w / 2, viddef.height / 2 - 110, "m_banner_video");
	Menu_AdjustCursor (&s_vid_menu, 1);
	Menu_Draw (&s_vid_menu);
}

const char *VID_MenuKey (int key)
{
	extern void M_PopMenu (void);
	static const char *sound = "misc/menu1.wav";

	switch (key)
	{
	case K_ESCAPE:
		M_PopMenu ();
		return NULL;
	case K_UPARROW:
		s_vid_menu.cursor--;
		Menu_AdjustCursor (&s_vid_menu, -1);
		break;
	case K_DOWNARROW:
		s_vid_menu.cursor++;
		Menu_AdjustCursor (&s_vid_menu, 1);
		break;
	case K_LEFTARROW:
		Menu_SlideItem (&s_vid_menu, -1);
		break;
	case K_RIGHTARROW:
		Menu_SlideItem (&s_vid_menu, 1);
		break;
	}
	return sound;
}
