/* Symbian (Open C) system glue: time, sleep, message box, small POSIX stubs. */
#include "platform/platform.h"
#include "common.h"
#include "e7_host.h"
#include <sys/time.h>
#include <unistd.h>
#include <time.h>
#include <pthread.h>

#if !E7PROF /* the profiler (prof/prof_host.c) runs on a virtual 30 fps clock */
double Platform_DoubleTime( void )
{
	static struct timeval t0;
	struct timeval t;
	if( !t0.tv_sec ) gettimeofday( &t0, NULL );
	gettimeofday( &t, NULL );
	return (double)( t.tv_sec - t0.tv_sec ) + (double)( t.tv_usec - t0.tv_usec ) * 1e-6;
}

void Platform_Sleep( int msec )
{
	struct timespec ts = { msec / 1000, ( msec % 1000 ) * 1000000 };
	nanosleep( &ts, NULL );
}
#endif

void Platform_MessageBox( const char *title, const char *message, qboolean parentMainWindow )
{
	e7host_fatal( message );
}

void Platform_ShellExecute( const char *path, const char *parms ) { }
void Posix_Daemonize( void ) { }
void Posix_SetupSigtermHandling( void ) { }
double Posix_GetCPUTime( void ) { return Platform_DoubleTime(); }
int Posix_GetNetDeviceAddresses( uint64_t *addresses, int max ) { return 0; }

void Platform_Vibrate( float life, char flags )
{
	e7host_vibrate( (int)( life * 1000.0f ));
}

void Platform_Vibrate2( float time, int low_freq, int high_freq, uint flags )
{
	e7host_vibrate( (int)( time * 1000.0f ));
}

void Platform_SetStatus( const char *status ) { }


/* whereami.c has no Symbian branch; the exe path is only used to restart */
int wai_getExecutablePath( char *out, int capacity, int *dirname_length ) { return -1; }
int wai_getModulePath( char *out, int capacity, int *dirname_length ) { return -1; }
