/*
 * net_e7.c -- networking for the E7 port.
 *
 * Real UDP multiplayer through the frontend's Qt sockets (e7host_net_* in
 * qt/main.cpp), the way the Quake II port does it: one socket bound to the
 * game port carries all traffic, id's design (Sys_SendPacket has no sock
 * parameter because there is only ever one socket). The engine pulls pending
 * datagrams with e7_net_pump() and queues them as SE_PACKET events; the
 * frontend delivers them on the GUI thread between frames.
 *
 * Single player against bots never touches this: loopback lives in net_chan.c.
 */
#include "../game/q_shared.h"
#include "../qcommon/qcommon.h"
#include "e7_host.h"

extern qboolean com_fullyInitialized;

/* Sys_QueEvent is defined in sys_e7.c (no header declares it) */
void Sys_QueEvent (int time, sysEventType_t type, int value, int value2, int ptrLength, void *ptr);

static int ip_open;		/* e7host socket bound to the game port */

qboolean Sys_StringToAdr (const char *s, netadr_t *a)
{
	if (!strcmp (s, "localhost"))
	{
		memset (a, 0, sizeof(*a));
		a->type = NA_LOOPBACK;
		return qtrue;
	}
	memset (a, 0, sizeof(*a));
	if (!e7host_resolve (s, a->ip))		/* name or dotted quad */
		return qfalse;
	a->type = NA_IP;		/* port is filled in by NET_StringToAdr */
	return qtrue;
}

void Sys_SendPacket (int length, const void *data, netadr_t to)
{
	if (!ip_open)
		return;
	if (to.type != NA_IP && to.type != NA_BROADCAST)
		return;		/* loopback and bots are handled by NET_SendPacket */
	e7host_net_send (to.ip, BigShort (to.port), data, length, to.type == NA_BROADCAST);
}

qboolean Sys_GetPacket (netadr_t *net_from, msg_t *net_message) { return qfalse; }

/*
=================
e7_net_pump

Pulls pending UDP datagrams from the frontend and queues them as SE_PACKET
events: [netadr_t][data], freed by Com_EventLoop with Z_Free. Like unix_main.c
does with Sys_GetPacket, but the socket lives in the Qt process side.
=================
*/
void e7_net_pump (void)
{
	static byte data[MAX_MSGLEN];	/* net_message's size, like id's Sys_GetPacket */
	int n, port;
	netadr_t from;

	if (!ip_open || !com_fullyInitialized)
		return;

	while ((n = e7host_net_recv (from.ip, &port, data, sizeof(data))) > 0)
	{
		byte *buf;
		int len;

		from.type = NA_IP;
		from.port = BigShort ((short) port);
		if (n >= (int) sizeof(data))
		{
			Com_Printf ("Oversize packet from %i.%i.%i.%i\n",
						from.ip[0], from.ip[1], from.ip[2], from.ip[3]);
			continue;		/* the datagram is consumed either way */
		}
		len = sizeof(netadr_t) + n;
		buf = Z_Malloc (len);
		*(netadr_t *) buf = from;
		memcpy (buf + sizeof(netadr_t), data, n);
		Sys_QueEvent (0, SE_PACKET, 0, 0, len, buf);
	}
}

/*
=================
Sys_IsLANAddress

LAN clients will have their rate var ignored and skip the authorize server.
id's class-based test against the phone's own address. Only a found address
is cached: Symbian often has none until a socket brings the Wi-Fi up, and a
cached miss would make every other phone an internet client for good.
=================
*/
qboolean Sys_IsLANAddress (netadr_t adr)
{
	static byte localIP[4];
	static int haveLocal, lastTry = -100000;

	if (adr.type == NA_LOOPBACK)
		return qtrue;
	if (adr.type != NA_IP)
		return qfalse;
	/* the client asks every frame: retry a miss at most every 5 s */
	if (!haveLocal && Sys_Milliseconds () - lastTry >= 5000) {
		lastTry = Sys_Milliseconds ();
		haveLocal = e7host_net_local_ip (localIP);
	}

	// Class A
	if ((adr.ip[0] & 0x80) == 0x00) {
		if (haveLocal && adr.ip[0] == localIP[0])		/* includes RFC1918 10.x */
			return qtrue;
		return qfalse;
	}

	// Class B
	if ((adr.ip[0] & 0xc0) == 0x80) {
		if (haveLocal && adr.ip[0] == localIP[0] && adr.ip[1] == localIP[1])
			return qtrue;
		/* RFC1918 class b block: 172.16-31.x */
		if (adr.ip[0] == 172 && haveLocal && localIP[0] == 172 &&
			(adr.ip[1] & 0xf0) == 16 && (localIP[1] & 0xf0) == 16)
			return qtrue;
		return qfalse;
	}

	// Class C
	if (haveLocal && adr.ip[0] == localIP[0] && adr.ip[1] == localIP[1] && adr.ip[2] == localIP[2])
		return qtrue;
	/* RFC1918 class c block: 192.168.x */
	if (adr.ip[0] == 192 && haveLocal && localIP[0] == 192 && adr.ip[1] == 168 && localIP[1] == 168)
		return qtrue;
	return qfalse;
}

void Sys_ShowIP (void)
{
	byte ip[4];

	if (e7host_net_local_ip (ip))
		Com_Printf ("IP: %i.%i.%i.%i\n", ip[0], ip[1], ip[2], ip[3]);
	else
		Com_Printf ("no network address found\n");
}

/*
=================
NET_Init

Opens the UDP socket, like id's NET_OpenIP: net_port (default 27960), trying
the next ten ports if it is taken. Failing leaves single player untouched.
=================
*/
void NET_Init (void)
{
	int i;
	cvar_t *net_port = Cvar_Get ("net_port", va ("%i", PORT_SERVER), 0);

	for (i = 0 ; i < 10 && !ip_open ; i++) {
		if (e7host_net_open ((int) net_port->value + i)) {
			ip_open = 1;
			Cvar_SetValue ("net_port", net_port->value + i);
			Com_Printf ("Opening IP socket: %i\n", (int) net_port->value + i);
		}
	}
	if (!ip_open)
		Com_Printf ("ERROR: could not open UDP socket, multiplayer disabled\n");
}

void NET_Shutdown (void)
{
	if (ip_open) {
		e7host_net_close ();
		ip_open = 0;
	}
}

void NET_Restart (void) { }

/* no dedicated server on the phone: never throttle */
void NET_Sleep (int msec) { }
