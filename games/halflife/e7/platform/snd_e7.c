/* Sound for the Nokia E7: the engine mixes into snd.buffer (DMA ring); the
 * frontend's QAudioOutput pulls from it via e7_audio_pull. */
#include "platform/platform.h"
#if XASH_SOUND == SOUND_E7
#include "common.h"
#include "sound.h"
#include "e7_host.h"
#include <pthread.h>

static pthread_mutex_t snd_lock = PTHREAD_MUTEX_INITIALIZER;
static int snd_open;

qboolean SNDDMA_Init( void )
{
	int samplecount = s_samplecount.value;

	if( !e7host_audio_open( SOUND_DMA_SPEED ))
	{
		Con_Printf( "Couldn't open audio\n" );
		return false;
	}
	if( !samplecount )
		samplecount = 0x8000;
	snd.format.speed = SOUND_DMA_SPEED;
	snd.format.channels = 2;
	snd.format.width = 2;
	snd.samples = samplecount * 2;
	snd.buffer = Mem_Calloc( sndpool, snd.samples * 2 );
	snd.samplepos = 0;
	snd.backend_name = "E7 QAudioOutput";
	snd.initialized = true;
	snd_open = 1;
	return true;
}

/* the mixer and e7_audio_pull both run on the GUI thread (pull happens after
 * hl_frame), so painting needs no lock. It mustn't take a plain mutex anyway:
 * S_Update nests BeginPainting (S_TransferPaintBuffer) and can return early
 * without Submit, which deadlocked the first frame with sound. */
void SNDDMA_BeginPainting( void ) { }
void SNDDMA_Submit( void ) { }
void SNDDMA_Activate( qboolean active ) { }

void SNDDMA_Shutdown( void )
{
	snd.initialized = false;
	if( snd_open )
		e7host_audio_close();
	snd_open = 0;
	pthread_mutex_lock( &snd_lock );
	if( snd.buffer )
	{
		Mem_Free( snd.buffer );
		snd.buffer = NULL;
	}
	pthread_mutex_unlock( &snd_lock );
}

int e7_audio_pull( char *dst, int len )
{
	int size, pos, wrapped, n = len;

	pthread_mutex_lock( &snd_lock );
	if( !snd.initialized || !snd.buffer )
	{
		pthread_mutex_unlock( &snd_lock );
		return 0;
	}
	size = snd.samples << 1;
	pos = snd.samplepos << 1;
	if( pos >= size ) pos = snd.samplepos = 0;
	wrapped = pos + n - size;
	if( wrapped < 0 )
	{
		memcpy( dst, snd.buffer + pos, n );
		snd.samplepos += n >> 1;
	}
	else
	{
		int rem = size - pos;
		memcpy( dst, snd.buffer + pos, rem );
		memcpy( dst + rem, snd.buffer, wrapped );
		snd.samplepos = wrapped >> 1;
	}
	if( snd.samplepos >= size ) snd.samplepos = 0;
	pthread_mutex_unlock( &snd_lock );
	return n;
}

qboolean VoiceCapture_Init( void ) { return false; }
qboolean VoiceCapture_Activate( qboolean activate ) { return false; }
qboolean VoiceCapture_Lock( qboolean lock ) { return false; }
void VoiceCapture_Shutdown( void ) { }
#endif
