/*
 * snd_e7.c -- Quake II "DMA" sound for the E7.
 *
 * The mixer (snd_mix.c) paints into a ring buffer exactly as it would for a
 * sound card. The Qt frontend plays the ring through QAudioOutput: it calls
 * e7_audio_pull() whenever the device has room, which advances the play
 * position the mixer sees. What has been played is zeroed, so an underrun
 * is silence rather than a loop of old audio.
 */
#include "../client/client.h"
#include "../client/snd_loc.h"
#include "e7_host.h"

#define RING_SAMPLES	32768		/* 16-bit values, both channels: 16384 frames */

static short	ring[RING_SAMPLES];
static int		readpos;			/* in samples (shorts) */
static int		snd_open;

qboolean SNDDMA_Init (void)
{
	cvar_t *khz = Cvar_Get ("s_khz", "22", CVAR_ARCHIVE);

	memset (&dma, 0, sizeof(dma));
	memset (ring, 0, sizeof(ring));
	readpos = 0;

	dma.speed = (khz->value >= 44) ? 44100 : (khz->value >= 22) ? 22050 : 11025;
	dma.channels = 2;
	dma.samplebits = 16;
	dma.samples = RING_SAMPLES;
	dma.submission_chunk = 1;
	dma.buffer = (unsigned char *) ring;
	dma.samplepos = 0;

	if (!e7host_audio_open (dma.speed))
	{
		Com_Printf ("SNDDMA_Init: no audio output\n");
		return false;
	}
	snd_open = 1;
	return true;
}

int SNDDMA_GetDMAPos (void)
{
	dma.samplepos = readpos;
	return dma.samplepos;
}

void SNDDMA_Shutdown (void)
{
	if (snd_open)
		e7host_audio_close ();
	snd_open = 0;
	dma.buffer = NULL;
}

void SNDDMA_BeginPainting (void)
{
}

void SNDDMA_Submit (void)
{
}

/* frontend side: copy up to maxbytes of the ring and advance the play position */
int e7_audio_pull (char *dst, int maxbytes)
{
	int n = 0;

	if (!snd_open)
		return 0;
	maxbytes &= ~3;
	while (n < maxbytes)
	{
		int chunk = (RING_SAMPLES - readpos) * 2;	/* bytes to the end of the ring */

		if (chunk > maxbytes - n)
			chunk = maxbytes - n;
		memcpy (dst + n, (char *) ring + readpos * 2, chunk);
		memset ((char *) ring + readpos * 2, 0, chunk);
		readpos = (readpos + chunk / 2) & (RING_SAMPLES - 1);
		n += chunk;
	}
	return n;
}
