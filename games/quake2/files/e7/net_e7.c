/*
 * net_e7.c -- networking for the E7: UDP over Open C sockets (from linux/net_udp.c,
 * IPX dropped) plus the loopback path a single-player game uses.
 * Sockets are only opened when a multiplayer game is joined or hosted (NET_Config).
 */
#include "../qcommon/qcommon.h"
#include <string.h>
#include "e7_host.h"

netadr_t	net_local_adr;

#define	MAX_LOOPBACK	4

typedef struct
{
	byte	data[MAX_MSGLEN];
	int		datalen;
} loopmsg_t;

typedef struct
{
	loopmsg_t	msgs[MAX_LOOPBACK];
	int			get, send;
} loopback_t;

static loopback_t	loopbacks[2];

static int ip_open[2];

qboolean NET_CompareAdr (netadr_t a, netadr_t b)
{
	return a.ip[0] == b.ip[0] && a.ip[1] == b.ip[1] && a.ip[2] == b.ip[2] && a.ip[3] == b.ip[3] && a.port == b.port;
}

qboolean NET_CompareBaseAdr (netadr_t a, netadr_t b)
{
	if (a.type != b.type)
		return false;
	if (a.type == NA_LOOPBACK)
		return true;
	return a.ip[0] == b.ip[0] && a.ip[1] == b.ip[1] && a.ip[2] == b.ip[2] && a.ip[3] == b.ip[3];
}

char *NET_AdrToString (netadr_t a)
{
	static char s[64];

	if (a.type == NA_LOOPBACK)
		return "loopback";
	Com_sprintf (s, sizeof(s), "%i.%i.%i.%i:%i", a.ip[0], a.ip[1], a.ip[2], a.ip[3], (a.port >> 8) | ((a.port & 255) << 8));
	return s;
}

char *NET_BaseAdrToString (netadr_t a)
{
	static char s[64];

	Com_sprintf (s, sizeof(s), "%i.%i.%i.%i", a.ip[0], a.ip[1], a.ip[2], a.ip[3]);
	return s;
}

/* localhost, name, name:port, 1.2.3.4, 1.2.3.4:27910 */
qboolean NET_StringToAdr (char *s, netadr_t *a)
{
	char copy[128], *colon;
	int port = 0;

	if (!strcmp (s, "localhost"))
	{
		memset (a, 0, sizeof(*a));
		a->type = NA_LOOPBACK;
		return true;
	}
	strncpy (copy, s, sizeof(copy) - 1);
	copy[sizeof(copy) - 1] = 0;
	if ((colon = strchr (copy, ':')) != NULL)
	{
		*colon = 0;
		port = atoi (colon + 1);
	}
	memset (a, 0, sizeof(*a));
	if (!e7host_resolve (copy, a->ip))
		return false;
	a->type = NA_IP;
	a->port = (unsigned short) (((port & 255) << 8) | ((port >> 8) & 255));	/* network order */
	return true;
}

qboolean NET_IsLocalAddress (netadr_t adr)
{
	return NET_CompareAdr (adr, net_local_adr);
}

static qboolean NET_GetLoopPacket (netsrc_t sock, netadr_t *net_from, sizebuf_t *net_message)
{
	int			i;
	loopback_t	*loop = &loopbacks[sock];

	if (loop->send - loop->get > MAX_LOOPBACK)
		loop->get = loop->send - MAX_LOOPBACK;
	if (loop->get >= loop->send)
		return false;

	i = loop->get & (MAX_LOOPBACK - 1);
	loop->get++;

	memcpy (net_message->data, loop->msgs[i].data, loop->msgs[i].datalen);
	net_message->cursize = loop->msgs[i].datalen;
	memset (net_from, 0, sizeof(*net_from));
	net_from->type = NA_LOOPBACK;
	return true;
}

static void NET_SendLoopPacket (netsrc_t sock, int length, void *data)
{
	int			i;
	loopback_t	*loop = &loopbacks[sock ^ 1];

	i = loop->send & (MAX_LOOPBACK - 1);
	loop->send++;
	memcpy (loop->msgs[i].data, data, length);
	loop->msgs[i].datalen = length;
}

qboolean NET_GetPacket (netsrc_t sock, netadr_t *net_from, sizebuf_t *net_message)
{
	int n, port;

	if (NET_GetLoopPacket (sock, net_from, net_message))
		return true;
	if (!ip_open[sock])
		return false;

	n = e7host_net_recv (sock, net_from->ip, &port, net_message->data, net_message->maxsize);
	if (n <= 0)
		return false;
	net_from->type = NA_IP;
	net_from->port = (unsigned short) (((port & 255) << 8) | ((port >> 8) & 255));
	if (n >= net_message->maxsize)
	{
		Com_Printf ("Oversize packet from %s\n", NET_AdrToString (*net_from));
		return false;
	}
	net_message->cursize = n;
	return true;
}

void NET_SendPacket (netsrc_t sock, int length, void *data, netadr_t to)
{
	int port;

	if (to.type == NA_LOOPBACK)
	{
		NET_SendLoopPacket (sock, length, data);
		return;
	}
	if ((to.type != NA_IP && to.type != NA_BROADCAST) || !ip_open[sock])
		return;
	port = ((to.port & 255) << 8) | (to.port >> 8);
	e7host_net_send (sock, to.ip, port, data, length, to.type == NA_BROADCAST);
}

void NET_Sleep (int msec)
{
}

/* a single player game only uses the loopback code */
void NET_Config (qboolean multiplayer)
{
	int i;

	if (!multiplayer)
	{
		for (i = 0; i < 2; i++)
			if (ip_open[i])
			{
				e7host_net_close (i);
				ip_open[i] = 0;
			}
	}
	else
	{
		cvar_t *port = Cvar_Get ("port", va ("%i", PORT_SERVER), CVAR_NOSET);

		if (!ip_open[NS_SERVER])
			ip_open[NS_SERVER] = e7host_net_open (NS_SERVER, (int) port->value);
		if (!ip_open[NS_CLIENT])
			ip_open[NS_CLIENT] = e7host_net_open (NS_CLIENT, 0);
		if (!ip_open[NS_SERVER] || !ip_open[NS_CLIENT])
			Com_Printf ("ERROR: could not open UDP sockets\n");
	}
}

void NET_Init (void)
{
}

void NET_Shutdown (void)
{
	NET_Config (false);
}
