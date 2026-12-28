/*
 * sys_e7.c -- Quake III system layer for the Nokia E7 (Symbian^3, Open C).
 *
 * The Qt frontend owns main() and the event loop and calls q3_init /
 * q3_frame / q3_shutdown on the GUI thread. Anything that would end the
 * program (Sys_Quit, Sys_Error) longjmps back out of the engine call instead
 * of calling exit().
 *
 * game (qagame), cgame and ui are compiled natively and linked in (see
 * Makefile.symbian: each module keeps only its renamed dllEntry/vmMain), and
 * Sys_LoadDll hands them out from a table, so no QVM interpreter runs.
 */
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <sys/time.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "../client/client.h"
#include "../qcommon/vm_local.h"
#include "e7_host.h"

extern qboolean com_fullyInitialized;

static jmp_buf	e7_abort;
static int		e7_armed;		/* e7_abort is valid */
static int		e7_dead;		/* the engine has stopped */
static FILE		*e7_logf;

/*
===============================================================================
log + errors
===============================================================================
*/
static void E7_Log (const char *s)
{
	if (!e7_logf)
	{
		char path[512];
		snprintf (path, sizeof(path), "%s/q3.log", e7host_user_path ());
		e7_logf = fopen (path, "w");
		if (!e7_logf)
			return;
	}
	fputs (s, e7_logf);
	fflush (e7_logf);
}

void Sys_Print (const char *msg)
{
	E7_Log (msg);
}

static void E7_Stop (void)
{
	e7_dead = 1;
	e7host_quit ();
	if (e7_armed)
		longjmp (e7_abort, 1);
}

void QDECL Sys_Error (const char *error, ...)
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
		e7_dead = 1;
		CL_Shutdown ();
		NET_Shutdown ();
	}
	E7_Stop ();
	exit (0);
}

void Sys_Init (void)
{
	Cvar_Set ("arch", "symbian");
	Cvar_Set ("username", "Player");
}

char *Sys_ConsoleInput (void) { return NULL; }
void Sys_ShowConsole (int level, qboolean quitOnClose) { }
void Sys_DisplaySystemConsole (qboolean show) { }
void Sys_SetErrorText (const char *text) { }
char *Sys_GetClipboardData (void) { return NULL; }
char *Sys_GetCurrentUser (void) { return "player"; }
int Sys_GetProcessorId (void) { return CPUID_GENERIC; }
qboolean Sys_LowPhysicalMemory (void) { return qtrue; }
unsigned int Sys_ProcessorCount (void) { return 1; }
qboolean Sys_CheckCD (void) { return qtrue; }
void Sys_BeginProfiling (void) { }
void Sys_EndProfiling (void) { }
int Sys_MonkeyShouldBeSpanked (void) { return 0; }

void Sys_SnapVector (float *v)
{
	v[0] = (float) floor (v[0] + 0.5f);
	v[1] = (float) floor (v[1] + 0.5f);
	v[2] = (float) floor (v[2] + 0.5f);
}

long fastftol (float f) { return (long) f; }

char *strlwr (char *s)
{
	char *p;
	for (p = s; *p; p++)
		*p = (char) tolower ((unsigned char) *p);
	return s;
}

/*
===============================================================================
statically linked game modules
===============================================================================
*/
typedef int (QDECL *syscall_t) (int, ...);
extern void game_dllEntry (syscall_t);
extern int  game_vmMain (int, ...);
extern void cgame_dllEntry (syscall_t);
extern int  cgame_vmMain (int, ...);
extern void ui_dllEntry (syscall_t);
extern int  ui_vmMain (int, ...);

static const struct {
	const char *name;
	void (*dllEntry) (syscall_t);
	int (*vmMain) (int, ...);
} e7_modules[] = {
	{ "qagame", game_dllEntry, game_vmMain },
	{ "cgame", cgame_dllEntry, cgame_vmMain },
	{ "ui", ui_dllEntry, ui_vmMain },
};

void * QDECL Sys_LoadDll (const char *name, char *fqpath, int (QDECL **entryPoint) (int, ...),
						  int (QDECL *systemcalls) (int, ...))
{
	int i;

	for (i = 0; i < (int) (sizeof(e7_modules) / sizeof(e7_modules[0])); i++)
		if (!Q_stricmp (name, e7_modules[i].name))
		{
			e7_modules[i].dllEntry (systemcalls);
			*entryPoint = e7_modules[i].vmMain;
			if (fqpath)
				Com_sprintf (fqpath, MAX_QPATH, "static:%s", name);
			Com_Printf ("Sys_LoadDll(%s): linked in\n", name);
			return (void *) e7_modules[i].vmMain;
		}
	return NULL;
}

void Sys_UnloadDll (void *dllHandle) { }

/*
===============================================================================
time: milliseconds since start, minus the time the frontend's menu was open
===============================================================================
*/
static int		e7_skipped;
int				sys_timeBase;

int Sys_Milliseconds (void)
{
	struct timeval	tp;
	static int		secbase;

	gettimeofday (&tp, NULL);
	if (!secbase)
		secbase = tp.tv_sec;
	return (tp.tv_sec - secbase) * 1000 + tp.tv_usec / 1000 - e7_skipped;
}

void e7_time_skip (int ms)
{
	if (ms > 0)
		e7_skipped += ms;
}

/*
===============================================================================
files
===============================================================================
*/
static char	homePath[MAX_OSPATH], installPath[MAX_OSPATH], cdPath[MAX_OSPATH];

void Sys_Mkdir (const char *path) { mkdir (path, 0777); }
char *Sys_Cwd (void)
{
	static char cwd[MAX_OSPATH];
	if (!getcwd (cwd, sizeof(cwd) - 1))
		strcpy (cwd, ".");
	return cwd;
}
void Sys_SetDefaultCDPath (const char *path) { Q_strncpyz (cdPath, path, sizeof(cdPath)); }
char *Sys_DefaultCDPath (void) { return cdPath; }
void Sys_SetDefaultInstallPath (const char *path) { Q_strncpyz (installPath, path, sizeof(installPath)); }
char *Sys_DefaultInstallPath (void) { return installPath[0] ? installPath : Sys_Cwd (); }
void Sys_SetDefaultHomePath (const char *path) { Q_strncpyz (homePath, path, sizeof(homePath)); }
char *Sys_DefaultHomePath (void) { return homePath[0] ? homePath : NULL; }

#define	MAX_FOUND_FILES	0x1000

static int IsDir (const char *path)
{
	struct stat st;
	return stat (path, &st) == 0 && S_ISDIR (st.st_mode);
}

static void Sys_ListFilteredFiles (const char *basedir, char *subdirs, char *filter, char **list, int *numfiles)
{
	char		search[MAX_OSPATH], newsubdirs[MAX_OSPATH], filename[MAX_OSPATH];
	DIR			*fdir;
	struct dirent *d;

	if (*numfiles >= MAX_FOUND_FILES - 1)
		return;
	if (strlen (subdirs))
		Com_sprintf (search, sizeof(search), "%s/%s", basedir, subdirs);
	else
		Com_sprintf (search, sizeof(search), "%s", basedir);
	if ((fdir = opendir (search)) == NULL)
		return;
	while ((d = readdir (fdir)) != NULL)
	{
		Com_sprintf (filename, sizeof(filename), "%s/%s", search, d->d_name);
		if (IsDir (filename))
		{
			if (Q_stricmp (d->d_name, ".") && Q_stricmp (d->d_name, ".."))
			{
				if (strlen (subdirs))
					Com_sprintf (newsubdirs, sizeof(newsubdirs), "%s/%s", subdirs, d->d_name);
				else
					Com_sprintf (newsubdirs, sizeof(newsubdirs), "%s", d->d_name);
				Sys_ListFilteredFiles (basedir, newsubdirs, filter, list, numfiles);
			}
		}
		if (*numfiles >= MAX_FOUND_FILES - 1)
			break;
		Com_sprintf (filename, sizeof(filename), "%s/%s", subdirs, d->d_name);
		if (!Com_FilterPath (filter, filename, qfalse))
			continue;
		list[*numfiles] = CopyString (filename);
		(*numfiles)++;
	}
	closedir (fdir);
}

char **Sys_ListFiles (const char *directory, const char *extension, char *filter, int *numfiles, qboolean wantsubs)
{
	struct dirent *d;
	DIR			*fdir;
	qboolean	dironly = wantsubs;
	char		search[MAX_OSPATH];
	int			nfiles, i;
	char		**listCopy;
	char		*list[MAX_FOUND_FILES];

	if (filter)
	{
		nfiles = 0;
		Sys_ListFilteredFiles (directory, "", filter, list, &nfiles);
		list[nfiles] = 0;
		*numfiles = nfiles;
		if (!nfiles)
			return NULL;
		listCopy = Z_Malloc ((nfiles + 1) * sizeof(*listCopy));
		for (i = 0; i < nfiles; i++)
			listCopy[i] = list[i];
		listCopy[i] = NULL;
		return listCopy;
	}

	if (!extension)
		extension = "";
	if (extension[0] == '/' && extension[1] == 0)
	{
		extension = "";
		dironly = qtrue;
	}

	nfiles = 0;
	if ((fdir = opendir (directory)) == NULL)
	{
		*numfiles = 0;
		return NULL;
	}
	while ((d = readdir (fdir)) != NULL)
	{
		int isdir;
		Com_sprintf (search, sizeof(search), "%s/%s", directory, d->d_name);
		isdir = IsDir (search);
		if ((dironly && !isdir) || (!dironly && isdir))
			continue;
		if (*extension)
		{
			if (strlen (d->d_name) < strlen (extension) ||
				Q_stricmp (d->d_name + strlen (d->d_name) - strlen (extension), extension))
				continue;
		}
		if (nfiles == MAX_FOUND_FILES - 1)
			break;
		list[nfiles++] = CopyString (d->d_name);
	}
	list[nfiles] = 0;
	closedir (fdir);

	*numfiles = nfiles;
	if (!nfiles)
		return NULL;
	listCopy = Z_Malloc ((nfiles + 1) * sizeof(*listCopy));
	for (i = 0; i < nfiles; i++)
		listCopy[i] = list[i];
	listCopy[i] = NULL;
	return listCopy;
}

void Sys_FreeFileList (char **list)
{
	int i;
	if (!list)
		return;
	for (i = 0; list[i]; i++)
		Z_Free (list[i]);
	Z_Free (list);
}

/* streamed file reads: plain stdio on the E7 */
void Sys_BeginStreamedFile (fileHandle_t f, int readahead) { }
void Sys_EndStreamedFile (fileHandle_t f) { }
int Sys_StreamedRead (void *buffer, int size, int count, fileHandle_t f) { return FS_Read (buffer, size * count, f); }
void Sys_StreamSeek (fileHandle_t f, int offset, int origin) { FS_Seek (f, offset, origin); }

/*
===============================================================================
events: the frontend's input goes into the queue between frames
===============================================================================
*/
#define	MAX_QUED_EVENTS		256
#define	MASK_QUED_EVENTS	(MAX_QUED_EVENTS - 1)

static sysEvent_t	eventQue[MAX_QUED_EVENTS];
static int			eventHead, eventTail;

void Sys_QueEvent (int time, sysEventType_t type, int value, int value2, int ptrLength, void *ptr)
{
	sysEvent_t *ev = &eventQue[eventHead & MASK_QUED_EVENTS];

	if (eventHead - eventTail >= MAX_QUED_EVENTS)
	{
		Com_Printf ("Sys_QueEvent: overflow\n");
		if (ev->evPtr)
			Z_Free (ev->evPtr);
		eventTail++;
	}
	eventHead++;
	if (time == 0)
		time = Sys_Milliseconds ();
	ev->evTime = time;
	ev->evType = type;
	ev->evValue = value;
	ev->evValue2 = value2;
	ev->evPtrLength = ptrLength;
	ev->evPtr = ptr;
}

sysEvent_t Sys_GetEvent (void)
{
	sysEvent_t ev;

	if (eventHead > eventTail)
	{
		eventTail++;
		return eventQue[(eventTail - 1) & MASK_QUED_EVENTS];
	}
	e7_net_pump ();	/* check for network packets, like unix_main.c */
	memset (&ev, 0, sizeof(ev));
	ev.evTime = Sys_Milliseconds ();
	return ev;
}

/*
===============================================================================
input from the frontend
===============================================================================
*/
static int e7_mdx, e7_mdy;		/* look deltas, sent once per frame */

void e7_key (int q3key, int down)
{
	if (q3key > 0 && q3key < MAX_KEYS)
		Sys_QueEvent (0, SE_KEY, q3key, down, 0, NULL);
}

void e7_char (int ch)
{
	if (ch > 0 && ch < 256)
		Sys_QueEvent (0, SE_CHAR, ch, 0, 0, NULL);
}

void e7_mouse (int dx, int dy)
{
	e7_mdx += dx;
	e7_mdy += dy;
}

void e7_joy (int axis, int value)
{
	if (axis < 0 || axis >= MAX_JOYSTICK_AXIS)
		return;
	if (value < -127) value = -127;
	if (value > 127) value = 127;
	cl.joystickAxis[axis] = value;
}

/* the UI draws 640x480 pillarboxed into the window (q3_ui uis.scale/bias) */
void e7_ui_cursor (int x, int y)
{
	int w, h;
	float scale, bias = 0;

	if (!uivm || !(cls.keyCatchers & KEYCATCH_UI))
		return;
	e7host_get_size (&w, &h);
	scale = h / 480.0f;
	if (w * 480 > h * 640)
		bias = 0.5f * (w - h * (640.0f / 480.0f));
	else
		scale = w / 640.0f;
	VM_Call (uivm, UI_MOUSE_EVENT, -10000, -10000);
	VM_Call (uivm, UI_MOUSE_EVENT, (int) ((x - bias) / scale), (int) (y / scale));
}

int e7_qtkey (int qk, int unicode)
{
	switch (qk)
	{
	case 0x01000000: return K_ESCAPE;
	case 0x01000001: return K_TAB;
	case 0x01000003: return K_BACKSPACE;
	case 0x01000004: case 0x01000005: case 0x01010000: return K_ENTER;
	case 0x01000006: return K_INS;
	case 0x01000007: return K_DEL;
	case 0x01000008: return K_PAUSE;
	case 0x01000010: return K_HOME;
	case 0x01000011: return K_END;
	case 0x01000012: return K_LEFTARROW;
	case 0x01000013: return K_UPARROW;
	case 0x01000014: return K_RIGHTARROW;
	case 0x01000015: return K_DOWNARROW;
	case 0x01000016: return K_PGUP;
	case 0x01000017: return K_PGDN;
	case 0x01000020: return K_SHIFT;
	case 0x01000021: return K_CTRL;
	case 0x01000023: return K_ALT;
	case 0x20: return K_SPACE;
	default: break;
	}
	if (qk >= 0x01000030 && qk <= 0x0100003b)
		return K_F1 + (qk - 0x01000030);
	if (qk >= 'A' && qk <= 'Z')
		return qk + 32;				/* binds use lowercase */
	if (qk > 0x20 && qk < 0x7f)
		return qk;
	if (unicode > 0x20 && unicode < 0x7f)
		return tolower (unicode);
	return 0;
}

void q3_command (const char *text)
{
	if (!e7_dead && com_fullyInitialized)
		Cbuf_AddText (text);
}

int q3_keycatcher (void) { return com_fullyInitialized ? cls.keyCatchers : KEYCATCH_UI; }
int q3_in_game (void) { return com_fullyInitialized && cls.state == CA_ACTIVE; }
float q3_cvar (const char *name) { return Cvar_VariableValue (name); }
void q3_cvar_set (const char *name, const char *value) { Cvar_Set (name, value); }

/*
===============================================================================
entry points for the frontend
===============================================================================
*/
int q3_init (const char *basedir, const char *homedir, const char *cmdline)
{
	static char cmd[2048];

	Sys_SetDefaultInstallPath (basedir);
	Sys_SetDefaultHomePath (homedir);
	Sys_SetDefaultCDPath ("");
	Q_strncpyz (cmd, cmdline ? cmdline : "", sizeof(cmd));

	if (setjmp (e7_abort))
	{
		e7_armed = 0;
		return 1;
	}
	e7_armed = 1;
	Com_Init (cmd);
	NET_Init ();
	e7_armed = 0;
	return 0;
}

int q3_frame (void)
{
	if (e7_dead)
		return 0;
	if (setjmp (e7_abort))
	{
		e7_armed = 0;
		return 0;
	}
	e7_armed = 1;
	if (e7_mdx || e7_mdy)
	{
		Sys_QueEvent (0, SE_MOUSE, e7_mdx, e7_mdy, 0, NULL);
		e7_mdx = e7_mdy = 0;
	}
	Com_Frame ();
	e7_armed = 0;
	return !e7_dead;
}

void q3_shutdown (void)
{
	if (e7_dead)
		return;
	if (setjmp (e7_abort))
	{
		e7_armed = 0;
		return;
	}
	e7_armed = 1;
	e7_dead = 1;
	CL_Shutdown ();
	NET_Shutdown ();
	e7_armed = 0;
}

/* camera splines (C++, Team Arena cutscenes): not built */
qboolean loadCamera (const char *name) { return qfalse; }
void startCamera (int time) { }
qboolean getCameraInfo (int time, vec3_t *origin, vec3_t *angles) { return qfalse; }

/* no QVM JIT on ARM: the modules are native, a .qvm would be interpreted */
void VM_Compile (vm_t *vm, vmHeader_t *header) { Com_Error (ERR_FATAL, "VM_Compile: no JIT on the E7"); }
int VM_CallCompiled (vm_t *vm, int *args) { return 0; }

/* key number by name ("MOUSE1", "ESCAPE"...), for the frontend */
int e7_qkey (const char *name) { return Key_StringToKeynum ((char *) name); }
