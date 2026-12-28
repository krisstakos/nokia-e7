/*
 * Half-Life on the Nokia E7: what the build leaves out.
 * No opus on the phone: voice chat (engine/client/sound/voice.c) and .opus
 * music are stubbed. Half-Life's own music is mp3 (libmpg123 is built in).
 */
#include "common.h"
#include "client.h"
#include "voice.h"
#include "soundlib.h"

CVAR_DEFINE_AUTO( voice_loopback, "0", 0, "voice chat is not available in this build" );

void CL_AddVoiceToDatagram( void ) { }
void Voice_RegisterCvars( void ) { Cvar_RegisterVariable( &voice_loopback ); }
qboolean Voice_Init( const char *pszCodecName, int quality, qboolean preinit ) { return false; }
void Voice_Idle( double frametime ) { }
qboolean Voice_IsRecording( void ) { return false; }
void Voice_RecordStop( void ) { }
void Voice_RecordStart( void ) { }
void Voice_Disconnect( void ) { }
void Voice_AddIncomingData( int ent, const byte *data, uint size, uint frames ) { }
void Voice_StopChannel( int entnum ) { }
void Voice_LoopbackAck( void ) { }
voice_audio_info_t Voice_GetAudioInfo( void ) { voice_audio_info_t i; memset( &i, 0, sizeof( i )); return i; }

qboolean Sound_LoadOggOpus( const char *name, const byte *buffer, fs_offset_t filesize ) { return false; }
stream_t *Stream_OpenOggOpus( const char *filename ) { return NULL; }
int Stream_ReadOggOpus( stream_t *stream, int bytes, void *buffer ) { return 0; }
int Stream_SetPosOggOpus( stream_t *stream, int newpos ) { return 0; }
int Stream_GetPosOggOpus( stream_t *stream ) { return 0; }
void Stream_FreeOggOpus( stream_t *stream ) { }
