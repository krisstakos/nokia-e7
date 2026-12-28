/* Entry points the Qt frontend calls; everything runs on the GUI thread. */
#include "platform/platform.h"
#include "common.h"
#include "e7_host.h"
#include <unistd.h>

static volatile int running;

int hl_running( void ) { return running; }

void hl_request_quit( void )
{
	Cbuf_AddText( "quit\n" );
}

/* console commands from the frontend (GL test cycle); run at the next frame */
void hl_command( const char *cmd )
{
	Cbuf_AddText( cmd );
	Cbuf_AddText( "\n" );
}

/* 1 while a level is being played (not loading, not in the menu) */
int hl_in_level( void )
{
	return CL_Active() && CL_IsInGame();
}

int Host_E7Frame( void );

/* Host_Main initialises and returns on Symbian (host.c); 0 on success */
int hl_init( const char *basedir, int argc, char **argv )
{
	int ret;
	if( basedir && *basedir )
		chdir( basedir );
	running = 1;
	ret = Host_Main( argc, argv, "valve", 0, NULL );
	if( ret != 0 || host.status == HOST_CRASHED )
		running = 0;
	return running ? 0 : -1;
}

int hl_frame( void )
{
	if( !running )
		return 0;
	if( !Host_E7Frame( ))
		running = 0;
	return running;
}
