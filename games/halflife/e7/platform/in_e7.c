/* Input for the Nokia E7: the Qt frontend (GUI thread) posts keys and touches
 * into a queue; the engine thread drains it in Platform_RunEvents. Touches go to
 * the engine's own touch layer (in_touch.c: on-screen buttons, sticks, menu). */
#include "platform/platform.h"
#if XASH_INPUT == INPUT_E7
#include "input.h"
#include "client.h"
#include "keydefs.h"
#include "vid_common.h"
#include "e7_host.h"
#include <pthread.h>

enum { EV_KEY, EV_CHAR, EV_TDOWN, EV_TMOVE, EV_TUP, EV_ACTIVE };
typedef struct { int type, a, b, c; } ev_t;
#define EVQ 256
static ev_t evq[EVQ];
static int evr, evw;
static pthread_mutex_t evlock = PTHREAD_MUTEX_INITIALIZER;
static float last_x[16], last_y[16];
static unsigned pad_buttons;
static short pad_axes[MAX_AXES];
static int pad_connected, pad_active;
static float motion_x, motion_y;
static struct {
	int connected;
	float axes[4], triggers[2];
	unsigned buttons;
} pad_input;

int e7_joystick_active( void ) { return pad_active; }

static void apply_pad( int connected, const float axes[4], const float triggers[2], unsigned buttons )
{
	static const engineAxis_t axis_map[] = {
		JOY_AXIS_SIDE, JOY_AXIS_FWD, JOY_AXIS_YAW, JOY_AXIS_PITCH, JOY_AXIS_LT, JOY_AXIS_RT
	};
	static const int button_map[] = {
		K_BACK_BUTTON, K_LSTICK, K_RSTICK, K_START_BUTTON,
		K_DPAD_UP, K_DPAD_RIGHT, K_DPAD_DOWN, K_DPAD_LEFT,
		0, 0, K_L1_BUTTON, K_R1_BUTTON, K_Y_BUTTON, K_B_BUTTON, K_A_BUTTON, K_X_BUTTON
	};

	if( connected != pad_connected )
	{
		pad_connected = connected;
		Joy_SetCapabilities( false, 0, connected ? "playstation" : NULL );
		/* DS3 L2/R2 are analog now. The engine's half-travel default feels
		 * stiffer than the old digital bit: press at a quarter, as GoldenEye. */
		if( connected )
		{
			if( Cvar_VariableInteger( "joy_lt_threshold" ) == 16384 )
				Cvar_SetValue( "joy_lt_threshold", 8192 );
			if( Cvar_VariableInteger( "joy_rt_threshold" ) == 16384 )
				Cvar_SetValue( "joy_rt_threshold", 8192 );
		}
	}
	int enabled = connected && Joy_IsActive();
	if( enabled && !pad_active )
	{
		for( int i = 0; i < 16; i++ )
			IN_TouchEvent( event_up, i, last_x[i], last_y[i], 0, 0 );
	}

	for( unsigned i = 0; i < sizeof( axis_map ) / sizeof( axis_map[0] ); i++ )
	{
		float value = enabled ? ( i < 4 ? axes[i] : triggers[i - 4] ) : 0;
		/* DS3 also exposes digital trigger bits when the pressure fields are absent. */
		if( enabled && i >= 4 && value == 0 && ( buttons & ( 1u << ( i + 4 ))))
			value = 1;
		short v = (short)( value * 32767 );
		if( v != pad_axes[i] )
		{
			pad_axes[i] = v;
			Joy_AxisMotionEvent( axis_map[i], v );
		}
	}
	if( !enabled ) buttons = 0;
	for( unsigned i = 0; i < sizeof( button_map ) / sizeof( button_map[0] ); i++ )
	{
		unsigned mask = 1u << i;
		if( button_map[i] && (( pad_buttons ^ buttons ) & mask ))
			Key_Event( button_map[i], ( buttons & mask ) != 0 );
	}
	pad_buttons = buttons;
	pad_active = enabled;
}

/* The frontend's frame call and Platform_RunEvents run on the same thread. */
void e7_joystick( int connected, const float axes[4], const float triggers[2], unsigned buttons )
{
	pad_input.connected = connected;
	pad_input.buttons = buttons;
	if( connected )
	{
		memcpy( pad_input.axes, axes, sizeof( pad_input.axes ));
		memcpy( pad_input.triggers, triggers, sizeof( pad_input.triggers ));
	}
}

static void post( int type, int a, int b, int c )
{
	pthread_mutex_lock( &evlock );
	if( ((evw + 1) % EVQ) != evr )
	{
		evq[evw].type = type; evq[evw].a = a; evq[evw].b = b; evq[evw].c = c;
		evw = (evw + 1) % EVQ;
	}
	pthread_mutex_unlock( &evlock );
}

/* Qt::Key -> engine key; 0 when unmapped */
static int map_key( int k )
{
	switch( k )
	{
	case 0x01000000: case 0x01000055: case 0x01100000: return K_ESCAPE; /* Esc, Menu, Context1 */
	case 0x01000001: case 0x01000002: return K_TAB;
	case 0x01000003: return K_BACKSPACE;
	case 0x01000004: case 0x01000005: return K_ENTER;
	case 0x01000006: return K_INS;
	case 0x01000007: return K_DEL;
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
	}
	if( k >= 0x01000030 && k <= 0x0100003b ) return K_F1 + ( k - 0x01000030 );
	if( k >= 'A' && k <= 'Z' ) return k - 'A' + 'a';
	if( k >= 32 && k < 127 ) return k;
	return 0;
}

int e7_key_event( int qt_key, int down, int unicode )
{
	int key = map_key( qt_key );
	if( !key ) return 0;
	post( EV_KEY, key, down, 0 );
	if( down && unicode >= 32 && unicode < 127 )
		post( EV_CHAR, unicode, 0, 0 );
	return 1;
}

void e7_all_keys_up( void ) { post( EV_ACTIVE, 0, 0, 0 ); }
void e7_touch_down( int id, int x, int y ) { post( EV_TDOWN, id, x, y ); }
void e7_touch_move( int id, int x, int y ) { post( EV_TMOVE, id, x, y ); }
void e7_touch_up( int id ) { post( EV_TUP, id, 0, 0 ); }
void e7_touch_all_up( void ) { int i; for( i = 0; i < 16; i++ ) post( EV_TUP, i, 0, 0 ); }
void e7_tv_out( int connected ) { }
void e7_accel( float x, float y, float z ) { }
void e7_active( int active ) { post( EV_ACTIVE, active, 0, 0 ); }

static void run_event( ev_t *e )
{
	int w = refState.width ? refState.width : 640, h = refState.height ? refState.height : 360;
	float x, y;
	int id;

	switch( e->type )
	{
	case EV_KEY:  Key_Event( e->a, e->b ); break;
	case EV_CHAR: CL_CharEvent( e->a ); break;
	case EV_TDOWN: case EV_TMOVE: case EV_TUP:
		if( pad_active && cls.key_dest == key_game && cls.state != ca_cinematic && e->type != EV_TUP )
			break;
		id = e->a & 15;
		x = (float)e->b / w;
		y = (float)e->c / h;
		if( e->type == EV_TDOWN )
		{
			last_x[id] = x; last_y[id] = y;
			IN_TouchEvent( event_down, id, x, y, 0, 0 );
		}
		else if( e->type == EV_TMOVE )
		{
			IN_TouchEvent( event_motion, id, x, y, x - last_x[id], y - last_y[id] );
			last_x[id] = x; last_y[id] = y;
		}
		else
			IN_TouchEvent( event_up, id, last_x[id], last_y[id], 0, 0 );
		break;
	case EV_ACTIVE:
		if( !e->a ) apply_pad( 0, NULL, NULL, 0 );
		if( !e->a ) { int k; for( k = 0; k < 256; k++ ) if( Key_IsDown( k )) Key_Event( k, false ); }
		break;
	}
}

void Platform_RunEvents( void )
{
	ev_t e;
	for( ;; )
	{
		pthread_mutex_lock( &evlock );
		if( evr == evw ) { pthread_mutex_unlock( &evlock ); break; }
		e = evq[evr];
		evr = (evr + 1) % EVQ;
		pthread_mutex_unlock( &evlock );
		run_event( &e );
	}
	apply_pad( pad_input.connected, pad_input.axes, pad_input.triggers, pad_input.buttons );
}

int e7_aim_available( void )
{
	return cls.key_dest == key_game && cls.state == ca_active && !cl.paused && !cl.intermission;
}

void e7_motion_aim( int engaged, float x, float y )
{
	if( engaged )
	{
		motion_x += x;
		motion_y += y;
	}
	else
	{
		motion_x = motion_y = 0;
	}
}

void Platform_MouseMove( float *x, float *y )
{
	const qboolean playing = pad_active && e7_aim_available();
	if( x ) *x = playing ? motion_x : 0;
	if( y ) *y = playing ? motion_y : 0;
	motion_x = motion_y = 0;
}
void Platform_EnableTextInput( qboolean enable, int x, int y, int w, int h ) { e7host_text_input( enable ); }
#endif
