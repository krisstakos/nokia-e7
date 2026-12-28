/*
 * sys_e7.c -- Quake II system layer for the Nokia E7 (Symbian^3, Open C).
 *
 * The Qt frontend owns main() and the event loop and calls q2_init / q2_frame /
 * q2_shutdown. Anything that would end the program (Sys_Quit, Sys_Error)
 * longjmps back out of the engine frame instead of calling exit().
 */
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/time.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "../qcommon/qcommon.h"
#include "../client/client.h"
#include "e7_host.h"

int			curtime;
unsigned	sys_frame_time;

static jmp_buf	e7_abort;
static int		e7_armed;		/* e7_abort is valid */
static int		e7_dead;		/* the engine has stopped */
static FILE		*e7_log;

extern void *GetGameAPI (void *import);

/*
===============================================================================
log + errors
===============================================================================
*/
static void E7_Log (const char *s)
{
	if (!e7_log)
	{
		char path[512];
		snprintf (path, sizeof(path), "%s/q2.log", e7host_user_path ());
		e7_log = fopen (path, "w");
		if (!e7_log)
			return;
	}
	fputs (s, e7_log);
	fflush (e7_log);
}

void Sys_ConsoleOutput (char *string)
{
	E7_Log (string);
}

void Sys_Printf (char *fmt, ...)
{
	va_list		argptr;
	char		text[1024];

	va_start (argptr, fmt);
	vsnprintf (text, sizeof(text), fmt, argptr);
	va_end (argptr);
	E7_Log (text);
}

static void E7_Stop (void)
{
	e7_dead = 1;
	e7host_quit ();
	if (e7_armed)
		longjmp (e7_abort, 1);
}

void Sys_Error (char *error, ...)
{
	va_list		argptr;
	char		text[1024];

	va_start (argptr, error);
	vsnprintf (text, sizeof(text), error, argptr);
	va_end (argptr);

	E7_Log ("Sys_Error: ");
	E7_Log (text);
	E7_Log ("\n");
	if (!e7_dead)
		e7host_fatal (text);
	E7_Stop ();
	exit (1);	/* not armed: nothing better to do */
}

void Sys_Quit (void)
{
	if (!e7_dead)
	{
		e7_dead = 1;		/* CL_Shutdown writes config.cfg */
		CL_Shutdown ();
		Qcommon_Shutdown ();
	}
	E7_Stop ();
	exit (0);
}

void Sys_Init (void)
{
}

void Sys_CopyProtect (void)
{
}

char *Sys_ConsoleInput (void)
{
	return NULL;
}

void Sys_SendKeyEvents (void)
{
	/* Qt delivers key and touch events between frames */
	sys_frame_time = Sys_Milliseconds ();
}

void Sys_AppActivate (void)
{
}

char *Sys_GetClipboardData (void)
{
	return NULL;
}

void Sys_UnloadGame (void)
{
}

/* the game is linked in statically (see the Makefile: game.o keeps only GetGameAPI) */
void *Sys_GetGameAPI (void *parms)
{
	return GetGameAPI (parms);
}

/*
===============================================================================
time
===============================================================================
*/
int Sys_Milliseconds (void)
{
	struct timeval	tp;
	static int		secbase;

	gettimeofday (&tp, NULL);
	if (!secbase)
	{
		secbase = tp.tv_sec;
		return tp.tv_usec / 1000;
	}
	curtime = (tp.tv_sec - secbase) * 1000 + tp.tv_usec / 1000;
	return curtime;
}

/*
===============================================================================
hunk: one malloc per Hunk_Begin; Hunk_End hands the unused tail back
===============================================================================
*/
#define HUNK_HDR	16
static byte	*hunk_base;
static int	hunk_max, hunk_cur;

void *Hunk_Begin (int maxsize)
{
	hunk_max = maxsize;
	hunk_cur = 0;
	hunk_base = malloc (maxsize + HUNK_HDR);
	if (!hunk_base)
		Sys_Error ("Hunk_Begin: unable to allocate %d bytes", maxsize);
	*(int *)hunk_base = 0;
	return hunk_base + HUNK_HDR;
}

void *Hunk_Alloc (int size)
{
	byte *buf;

	size = (size + 31) & ~31;
	if (hunk_cur + size > hunk_max)
		Sys_Error ("Hunk_Alloc overflow");
	buf = hunk_base + HUNK_HDR + hunk_cur;
	hunk_cur += size;
	// The engine assumes hunk memory starts zeroed (it does on PC, mmap'd);
	// a glpoly_t's unset 'chain' pointer otherwise crashes the world draw.
	memset (buf, 0, size);
	return buf;
}

int Hunk_End (void)
{
	byte *n = realloc (hunk_base, hunk_cur + HUNK_HDR);

	if (n != hunk_base)
		Sys_Error ("Hunk_End: realloc moved the block");
	return hunk_cur;
}

void Hunk_Free (void *base)
{
	if (base)
		free ((byte *)base - HUNK_HDR);
}

/*
===============================================================================
files
===============================================================================
*/
void Sys_Mkdir (char *path)
{
	mkdir (path, 0777);
}

static char		findbase[MAX_OSPATH];
static char		findpattern[MAX_OSPATH];
static char		findpath[MAX_OSPATH];
static DIR		*fdir;

/* '*' and '?' only, case-insensitive */
static int E7_Match (const char *pat, const char *s)
{
	for (; *pat; pat++, s++)
	{
		if (*pat == '*')
		{
			while (pat[1] == '*') pat++;
			if (!pat[1]) return 1;
			for (; *s; s++)
				if (E7_Match (pat + 1, s)) return 1;
			return 0;
		}
		if (!*s) return 0;
		if (*pat != '?' && tolower ((unsigned char)*pat) != tolower ((unsigned char)*s))
			return 0;
	}
	return !*s;
}

static int E7_Compare (const char *name, unsigned musthave, unsigned canthave)
{
	struct stat st;
	char full[MAX_OSPATH];
	unsigned flags = 0;

	snprintf (full, sizeof(full), "%s/%s", findbase, name);
	if (stat (full, &st) == 0 && S_ISDIR (st.st_mode))
		flags |= SFF_SUBDIR;
	if ((flags & canthave) || (musthave & ~flags))
		return 0;
	return 1;
}

char *Sys_FindFirst (char *path, unsigned musthave, unsigned canhave)
{
	char *p;

	if (fdir)
		Sys_Error ("Sys_FindFirst without close");

	strcpy (findbase, path);
	if ((p = strrchr (findbase, '/')) != NULL)
	{
		*p = 0;
		strcpy (findpattern, p + 1);
	}
	else
	{
		strcpy (findpattern, path);
		strcpy (findbase, ".");
	}
	if (!strcmp (findpattern, "*.*"))
		strcpy (findpattern, "*");

	if ((fdir = opendir (findbase)) == NULL)
		return NULL;
	return Sys_FindNext (musthave, canhave);
}

char *Sys_FindNext (unsigned musthave, unsigned canhave)
{
	struct dirent *d;

	if (!fdir)
		return NULL;
	while ((d = readdir (fdir)) != NULL)
	{
		if (!strcmp (d->d_name, ".") || !strcmp (d->d_name, ".."))
			continue;
		if (!E7_Match (findpattern, d->d_name))
			continue;
		if (!E7_Compare (d->d_name, musthave, canhave))
			continue;
		snprintf (findpath, sizeof(findpath), "%s/%s", findbase, d->d_name);
		return findpath;
	}
	return NULL;
}

void Sys_FindClose (void)
{
	if (fdir)
		closedir (fdir);
	fdir = NULL;
}

/*
===============================================================================
entry points for the frontend
===============================================================================
*/
int q2_init (const char *basedir)
{
	static char arg0[] = "quake2", arg1[] = "+set", arg2[] = "basedir";
	static char arg4[] = "+set", arg5[] = "game", arg6[] = "";
	static char arg7[] = "+set", arg8[] = "s_khz", arg9[] = "22";
	static char arg10[] = "+set", arg11[] = "s_loadas8bit", arg12[] = "0";
	/* gunfire and explosions light the walls with a glow instead of rebuilding
	   and re-sending their lightmaps: those uploads made the worst stutters
	   (up to 33 ms of one frame on the E7) */
	static char arg16[] = "+set", arg17[] = "gl_flashblend", arg18[] = "1";
	static char menu[] = "+menu_main";
	static char path[512];
	char *argv[24];
	int argc = 0;

	strncpy (path, basedir, sizeof(path) - 1);
	argv[argc++] = arg0;
	argv[argc++] = arg1; argv[argc++] = arg2; argv[argc++] = path;
	argv[argc++] = arg4; argv[argc++] = arg5; argv[argc++] = arg6;
	argv[argc++] = arg7; argv[argc++] = arg8; argv[argc++] = arg9;
	argv[argc++] = arg10; argv[argc++] = arg11; argv[argc++] = arg12;
	argv[argc++] = arg16; argv[argc++] = arg17; argv[argc++] = arg18;
	/* Open the menu before loading a map or starting the attract loop. */
	argv[argc++] = menu;

	if (setjmp (e7_abort))
		return 1;
	e7_armed = 1;
	Qcommon_Init (argc, argv);
	return 0;
}

int q2_frame (int msec)
{
	if (e7_dead)
		return 0;
	if (setjmp (e7_abort))
		return 0;
	e7_armed = 1;
	if (msec < 1)
		msec = 1;
	Qcommon_Frame (msec);
	return !e7_dead;
}

void q2_shutdown (void)
{
	if (e7_dead)
		return;
	e7_dead = 1;
	if (setjmp (e7_abort))
		return;
	e7_armed = 1;
	CL_Shutdown ();		/* writes config.cfg, stops sound and video */
}
