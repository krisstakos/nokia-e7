/* E7: no SDL_net on Symbian. Networking (Crowd Control, Sail, Anchor) is built
 * but can't connect: every call fails, so enabling it in the menu just retries. */
#pragma once
#include <SDL2/SDL_stdinc.h>

typedef struct { Uint32 host; Uint16 port; } IPaddress;
typedef struct _TCPsocket* TCPsocket;
typedef struct _SDLNet_SocketSet* SDLNet_SocketSet;

static inline int SDLNet_Init(void) { return 0; }
static inline void SDLNet_Quit(void) {}
static inline const char* SDLNet_GetError(void) { return "networking is not available on this phone"; }
static inline int SDLNet_ResolveHost(IPaddress* a, const char* h, Uint16 p) { (void)h; if (a) { a->host = 0; a->port = p; } return -1; }
static inline TCPsocket SDLNet_TCP_Open(IPaddress* a) { (void)a; return (TCPsocket)0; }
static inline void SDLNet_TCP_Close(TCPsocket s) { (void)s; }
static inline int SDLNet_TCP_Send(TCPsocket s, const void* d, int n) { (void)s; (void)d; (void)n; return 0; }
static inline int SDLNet_TCP_Recv(TCPsocket s, void* d, int n) { (void)s; (void)d; (void)n; return -1; }
static inline SDLNet_SocketSet SDLNet_AllocSocketSet(int n) { (void)n; return (SDLNet_SocketSet)0; }
static inline void SDLNet_FreeSocketSet(SDLNet_SocketSet s) { (void)s; }
static inline int SDLNet_TCP_AddSocket(SDLNet_SocketSet s, TCPsocket t) { (void)s; (void)t; return -1; }
static inline int SDLNet_CheckSockets(SDLNet_SocketSet s, Uint32 t) { (void)s; (void)t; return -1; }
