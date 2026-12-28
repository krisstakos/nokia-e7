/*
 * OpenGL ES 2.0 stand-in for the E7 profile of ref_gl (prof_host.c).
 *
 * No pixels are drawn. Each call does the CPU work the phone's driver has to
 * do for it anyway, so it is counted like the game's own code:
 *  - draws with client-side vertex arrays (gl2_shim on ES 2.0 has no VAO or
 *    mapped buffers): copy every enabled attribute's vertices (and indices)
 *  - glTexImage2D / glTexSubImage2D / glBufferData: copy the data
 * and is counted (e7gl), so analyze.py can add an estimate of the driver's
 * own per-call overhead and report the GPU's load (draws, vertices).
 * Queries return what an ES 2.0 driver without extensions would.
 *
 * Enum arguments are checked against ES 2.0 core: whatever a real driver
 * would reject with GL_INVALID_ENUM is printed once per call and value
 * ("ES2 INVALID_ENUM: glEnable 0xde1").
 */
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

typedef unsigned int GLenum, GLuint, GLbitfield;
typedef int GLint, GLsizei;
typedef unsigned char GLboolean, GLubyte;
typedef float GLfloat;
typedef intptr_t GLsizeiptr, GLintptr;

/* calls per GL function while gl_hist_on (level frames): which calls the
   renderer makes per draw */
static struct { const char *name; unsigned long n; } gl_hist[160];
int gl_hist_on;
static void gl_hist_add( const char *name )
{
	int i;
	for( i = 0; i < 160 && gl_hist[i].name; i++ )
		if( gl_hist[i].name == name ) { gl_hist[i].n++; return; }
	if( i < 160 ) { gl_hist[i].name = name; gl_hist[i].n = 1; }
}
void gl_hist_dump( FILE *f, int frames )
{
	int i, j;
	for( i = 0; i < 160 && gl_hist[i].name; i++ )
		for( j = i + 1; j < 160 && gl_hist[j].name; j++ )
			if( gl_hist[j].n > gl_hist[i].n ) { typeof( gl_hist[0] ) t = gl_hist[i]; gl_hist[i] = gl_hist[j]; gl_hist[j] = t; }
	for( i = 0; i < 160 && gl_hist[i].name; i++ )
	{
		if( gl_hist[i].n ) fprintf( f, "  %8.1f/frame %s\n", (double)gl_hist[i].n / frames, gl_hist[i].name );
		gl_hist[i].n = 0;
	}
}
#define E7CALL() do { e7gl.calls++; if( gl_hist_on ) gl_hist_add( __func__ ); } while( 0 )
struct e7gl_stats
{
	unsigned calls, draws, verts, tex_bytes, buf_bytes, textures;
} e7gl;

/* ---- ES 2.0 enum validation --------------------------------------------- */
static int in_list( GLenum v, const GLenum *l, int n )
{
	while( n-- > 0 )
		if( l[n] == v ) return 1;
	return 0;
}
#define IN( v, ... ) ( in_list( v, (const GLenum[]){ __VA_ARGS__ }, sizeof( (GLenum[]){ __VA_ARGS__ } ) / sizeof( GLenum )))
static void bad_enum( const char *func, GLenum v )
{
	static struct { const char *f; GLenum v; } seen[256];
	static int nseen;
	int i;
	for( i = 0; i < nseen; i++ )
		if( seen[i].f == func && seen[i].v == v ) return;
	if( nseen < 256 ) { seen[nseen].f = func; seen[nseen].v = v; nseen++; }
	fprintf( stderr, "ES2 INVALID_ENUM: %s 0x%x\n", func, v );
}
#define CHECK( func, v, ... ) do { if( !IN( v, __VA_ARGS__ )) bad_enum( func, v ); } while( 0 )
#define TEX_TARGETS 0x0DE1, 0x8513
#define TEXIMG_TARGETS 0x0DE1, 0x8515, 0x8516, 0x8517, 0x8518, 0x8519, 0x851A
#define FORMATS 0x1906, 0x1907, 0x1908, 0x1909, 0x190A
#define PIXTYPES 0x1401, 0x8363, 0x8033, 0x8034
#define CAPS 0x0B44, 0x0BE2, 0x0BD0, 0x0B90, 0x0B71, 0x0C11, 0x8037, 0x809E, 0x80A0
#define BLEND_FACTORS 0, 1, 0x300, 0x301, 0x302, 0x303, 0x304, 0x305, 0x306, 0x307, 0x308, 0x8001, 0x8002, 0x8003, 0x8004

/* arguments with long ES 2.0 lists: print each new value once (HLPROF_GLARGS) */
static void note_arg( const char *func, GLenum v )
{
	static int on = -1;
	if( on < 0 ) on = getenv( "HLPROF_GLARGS" ) != NULL;
	if( on ) bad_enum( func, v );
}
static void s_glActiveTexture( GLenum u ) { E7CALL(); CHECK( "glActiveTexture", u, 0x84C0, 0x84C1, 0x84C2, 0x84C3, 0x84C4, 0x84C5, 0x84C6, 0x84C7 ); }
static void s_glClear( GLbitfield m ) { E7CALL(); if( m & ~( 0x100u | 0x400u | 0x4000u )) bad_enum( "glClear", m ); }
static void s_glFrontFace( GLenum m ) { E7CALL(); CHECK( "glFrontFace", m, 0x900, 0x901 ); }
static void s_glBlendEquation( GLenum m ) { E7CALL(); CHECK( "glBlendEquation", m, 0x8006, 0x800A, 0x800B ); }

static void s_glEnable( GLenum cap ) { E7CALL(); CHECK( "glEnable", cap, CAPS ); }
static void s_glDisable( GLenum cap ) { E7CALL(); CHECK( "glDisable", cap, CAPS ); }
static GLboolean s_glIsEnabled( GLenum cap ) { E7CALL(); CHECK( "glIsEnabled", cap, CAPS ); return 0; }
static void check_texparam( const char *f, GLenum t, GLenum pname, GLint param )
{
	CHECK( f, t, TEX_TARGETS );
	CHECK( f, pname, 0x2800, 0x2801, 0x2802, 0x2803 );
	if( pname == 0x2800 ) CHECK( f, param, 0x2600, 0x2601 );
	if( pname == 0x2801 ) CHECK( f, param, 0x2600, 0x2601, 0x2700, 0x2701, 0x2702, 0x2703 );
	if( pname == 0x2802 || pname == 0x2803 ) CHECK( f, param, 0x2901, 0x812F, 0x8370 );
}
static void s_glTexParameteri( GLenum t, GLenum p, GLint v ) { E7CALL(); check_texparam( "glTexParameteri", t, p, v ); }
static void s_glTexParameterf( GLenum t, GLenum p, GLfloat v ) { E7CALL(); check_texparam( "glTexParameterf", t, p, (GLint)v ); }
static void s_glTexParameteriv( GLenum t, GLenum p, const GLint *v ) { E7CALL(); check_texparam( "glTexParameteriv", t, p, *v ); }
static void s_glTexParameterfv( GLenum t, GLenum p, const GLfloat *v ) { E7CALL(); check_texparam( "glTexParameterfv", t, p, (GLint)*v ); }
static void s_glPixelStorei( GLenum p, GLint v ) { E7CALL(); CHECK( "glPixelStorei", p, 0x0D05, 0x0CF5 ); }
static void s_glHint( GLenum t, GLenum m ) { E7CALL(); CHECK( "glHint", t, 0x8192 ); }
static void s_glBlendFunc( GLenum a, GLenum b ) { E7CALL(); CHECK( "glBlendFunc", a, BLEND_FACTORS, 0x308 ); CHECK( "glBlendFunc", b, BLEND_FACTORS ); }
static void s_glDepthFunc( GLenum f ) { E7CALL(); CHECK( "glDepthFunc", f, 0x200, 0x201, 0x202, 0x203, 0x204, 0x205, 0x206, 0x207 ); }
static void s_glCullFace( GLenum m ) { E7CALL(); CHECK( "glCullFace", m, 0x404, 0x405, 0x408 ); }
static void s_glBindTexture( GLenum t, GLuint id ) { E7CALL(); CHECK( "glBindTexture", t, TEX_TARGETS ); }

static unsigned char scratch[4 << 20];   /* the "GPU memory" copies go to */
static unsigned scratch_pos;
static GLuint next_id = 1;

static void copy_out( const void *src, unsigned bytes )
{
	if( !src || !bytes )
		return;
	while( bytes )
	{
		unsigned n = bytes;
		if( scratch_pos + n > sizeof( scratch ))
			scratch_pos = 0;
		if( n > sizeof( scratch ))
			n = sizeof( scratch );
		memcpy( scratch + scratch_pos, src, n );
		scratch_pos += ( n + 15 ) & ~15u;
		src = (const char *)src + n;
		bytes -= n;
	}
}

/* ---- client-side vertex arrays -------------------------------------------- */
#define MAX_ATTRIBS 8
static struct { int enabled, size, stride; GLenum type; const void *ptr; } attr[MAX_ATTRIBS];
static GLuint bound_array_buffer, bound_element_buffer;

static int type_size( GLenum type )
{
	switch( type )
	{
	case 0x1400: case 0x1401: return 1;  /* BYTE, UNSIGNED_BYTE */
	case 0x1402: case 0x1403: return 2;  /* SHORT, UNSIGNED_SHORT */
	default: return 4;                   /* FLOAT, FIXED, INT */
	}
}

static void copy_vertices( unsigned first, unsigned count )
{
	int i;
	if( bound_array_buffer )
		return; /* in a VBO already */
	for( i = 0; i < MAX_ATTRIBS; i++ )
	{
		unsigned esize, stride;
		if( !attr[i].enabled || !attr[i].ptr )
			continue;
		esize = attr[i].size * type_size( attr[i].type );
		stride = attr[i].stride ? attr[i].stride : esize;
		if( stride == esize )
			copy_out( (const char *)attr[i].ptr + first * stride, count * esize );
		else
		{
			unsigned v;
			for( v = 0; v < count; v++ )
				copy_out( (const char *)attr[i].ptr + ( first + v ) * stride, esize );
		}
	}
}

static void s_glDrawArrays( GLenum mode, GLint first, GLsizei count )
{
	E7CALL(); e7gl.draws++; e7gl.verts += count;
	CHECK( "glDrawArrays", mode, 0, 1, 2, 3, 4, 5, 6 );
	copy_vertices( first, count );
}

static void s_glDrawElements( GLenum mode, GLsizei count, GLenum type, const void *indices )
{
	unsigned maxv = 0, i;
	E7CALL(); e7gl.draws++; e7gl.verts += count;
	CHECK( "glDrawElements mode", mode, 0, 1, 2, 3, 4, 5, 6 );
	CHECK( "glDrawElements type", type, 0x1401, 0x1403 );
	if( bound_element_buffer )
		return;
	/* the driver walks the indices for the vertex range it must copy */
	for( i = 0; i < (unsigned)count; i++ )
	{
		unsigned v = type == 0x1405 ? ((const uint32_t *)indices)[i] :
			type == 0x1401 ? ((const uint8_t *)indices)[i] : ((const uint16_t *)indices)[i];
		if( v > maxv ) maxv = v;
	}
	copy_out( indices, count * type_size( type ));
	copy_vertices( 0, maxv + 1 );
}

static void s_glVertexAttribPointer( GLuint i, GLint size, GLenum type, GLboolean norm, GLsizei stride, const void *ptr )
{
	E7CALL();
	CHECK( "glVertexAttribPointer", type, 0x1400, 0x1401, 0x1402, 0x1403, 0x1406, 0x140C );
	if( i >= MAX_ATTRIBS ) return;
	attr[i].size = size; attr[i].type = type; attr[i].stride = stride; attr[i].ptr = ptr;
}
static void s_glEnableVertexAttribArray( GLuint i ) { E7CALL(); if( i < MAX_ATTRIBS ) attr[i].enabled = 1; }
static void s_glDisableVertexAttribArray( GLuint i ) { E7CALL(); if( i < MAX_ATTRIBS ) attr[i].enabled = 0; }
static void s_glBindBuffer( GLenum target, GLuint b )
{
	E7CALL();
	CHECK( "glBindBuffer", target, 0x8892, 0x8893 );
	if( target == 0x8892 ) bound_array_buffer = b;
	else bound_element_buffer = b;
}
static void s_glBufferData( GLenum t, GLsizeiptr size, const void *data, GLenum usage )
{
	E7CALL(); e7gl.buf_bytes += size; copy_out( data, size );
}
static void s_glBufferSubData( GLenum t, GLintptr off, GLsizeiptr size, const void *data )
{
	E7CALL(); e7gl.buf_bytes += size; copy_out( data, size );
}

/* ---- textures ------------------------------------------------------------ */
static unsigned pixel_bytes( GLenum format, GLenum type )
{
	if( type == 0x8363 || type == 0x8033 || type == 0x8034 ) return 2; /* 565, 4444, 5551 */
	switch( format )
	{
	case 0x1908: return 4;                     /* RGBA */
	case 0x1907: return 3;                     /* RGB */
	case 0x190A: return 2;                     /* LUMINANCE_ALPHA */
	default: return 1;                         /* ALPHA, LUMINANCE */
	}
}
static void s_glTexImage2D( GLenum t, GLint level, GLint ifmt, GLsizei w, GLsizei h, GLint border, GLenum fmt, GLenum type, const void *px )
{
	unsigned n = w * h * pixel_bytes( fmt, type );
	E7CALL(); e7gl.tex_bytes += n; copy_out( px, n );
	CHECK( "glTexImage2D target", t, TEXIMG_TARGETS );
	CHECK( "glTexImage2D format", fmt, FORMATS );
	CHECK( "glTexImage2D type", type, PIXTYPES );
	if( (GLenum)ifmt != fmt ) bad_enum( "glTexImage2D internalformat != format", ifmt );
}
static void s_glTexSubImage2D( GLenum t, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum type, const void *px )
{
	unsigned n = w * h * pixel_bytes( fmt, type );
	E7CALL(); e7gl.tex_bytes += n; copy_out( px, n );
	CHECK( "glTexSubImage2D target", t, TEXIMG_TARGETS );
	CHECK( "glTexSubImage2D format", fmt, FORMATS );
	CHECK( "glTexSubImage2D type", type, PIXTYPES );
}
static void s_glCompressedTexImage2D( GLenum t, GLint l, GLenum f, GLsizei w, GLsizei h, GLint b, GLsizei size, const void *d )
{
	E7CALL(); e7gl.tex_bytes += size; copy_out( d, size );
}

/* ---- object names and queries --------------------------------------------- */
static void gen( GLsizei n, GLuint *ids ) { E7CALL(); while( n-- > 0 ) *ids++ = next_id++; }
static void s_glGenTextures( GLsizei n, GLuint *ids ) { e7gl.textures += n; gen( n, ids ); }
static GLuint s_glCreate( void ) { E7CALL(); return next_id++; }
static GLint s_glGetLocation( GLuint prog, const char *name ) { E7CALL(); return (GLint)( next_id++ & 0xff ); }
static GLenum s_glCheckFramebufferStatus( GLenum t ) { E7CALL(); return 0x8CD5; }

static const GLubyte *s_glGetString( GLenum name )
{
	E7CALL();
	switch( name )
	{
	case 0x1F00: return (const GLubyte *)"Broadcom";
	case 0x1F01: return (const GLubyte *)"E7 profile stub (VideoCore III class)";
	case 0x1F02: return (const GLubyte *)"OpenGL ES 2.0";
	case 0x8B8C: return (const GLubyte *)"OpenGL ES GLSL ES 1.00";
	default: return (const GLubyte *)"";
	}
}

static void s_glGetIntegerv( GLenum p, GLint *v )
{
	E7CALL();
	note_arg( "glGetIntegerv", p );
	switch( p )
	{
	case 0x0D33: *v = 2048; break;              /* MAX_TEXTURE_SIZE */
	case 0x851C: *v = 2048; break;              /* MAX_CUBE_MAP_TEXTURE_SIZE */
	case 0x84E8: *v = 2048; break;              /* MAX_RENDERBUFFER_SIZE */
	case 0x8872: case 0x8B4D: case 0x8B4C: *v = 8; break; /* texture image units */
	case 0x8869: *v = 8; break;                 /* MAX_VERTEX_ATTRIBS */
	case 0x8DFB: *v = 128; break;               /* MAX_VERTEX_UNIFORM_VECTORS */
	case 0x8DFC: *v = 8; break;                 /* MAX_VARYING_VECTORS */
	case 0x8DFD: *v = 64; break;                /* MAX_FRAGMENT_UNIFORM_VECTORS */
	case 0x0BA2: v[0] = v[1] = 0; v[2] = 640; v[3] = 360; break; /* VIEWPORT */
	case 0x0D3A: v[0] = 2048; v[1] = 2048; break; /* MAX_VIEWPORT_DIMS */
	case 0x0D52: case 0x0D54: *v = 5; break;    /* RED/BLUE_BITS */
	case 0x0D53: *v = 6; break;                 /* GREEN_BITS */
	case 0x0D56: *v = 16; break;                /* DEPTH_BITS */
	default: *v = 0;
	}
}
static void s_glGetFloatv( GLenum p, GLfloat *v ) { E7CALL(); note_arg( "glGetFloatv", p ); *v = 0; }
static void s_glGetBooleanv( GLenum p, GLboolean *v ) { E7CALL(); note_arg( "glGetBooleanv", p ); *v = 0; }
static void s_glGetiv( GLuint obj, GLenum p, GLint *v )
{
	E7CALL();
	/* COMPILE_STATUS, LINK_STATUS, VALIDATE_STATUS: ok; logs empty */
	*v = ( p == 0x8B81 || p == 0x8B82 || p == 0x8B83 ) ? 1 : 0;
}
static void s_glGetInfoLog( GLuint obj, GLsizei max, GLsizei *len, char *log )
{
	E7CALL();
	if( len ) *len = 0;
	if( log && max > 0 ) log[0] = 0;
}
static void s_glReadPixels( GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum t, void *px )
{
	E7CALL();
	memset( px, 0, w * h * pixel_bytes( f, t ));
}

/* everything else: state changes, uniforms, binds... (any ARM call can go
 * to this; the return value 0 is right for glGetError, glIs*) */
static int s_generic( void ) { E7CALL(); return 0; }

static int s_n_glUseProgram( void ) { E7CALL(); return 0; }
static int s_n_glUniform1f( void ) { E7CALL(); return 0; }
static int s_n_glUniform1i( void ) { E7CALL(); return 0; }
static int s_n_glUniform4f( void ) { E7CALL(); return 0; }
static int s_n_glUniform4fv( void ) { E7CALL(); return 0; }
static int s_n_glUniformMatrix4fv( void ) { E7CALL(); return 0; }
static int s_n_glDepthMask( void ) { E7CALL(); return 0; }
static int s_n_glColorMask( void ) { E7CALL(); return 0; }
static int s_n_glPolygonOffset( void ) { E7CALL(); return 0; }
static int s_n_glViewport( void ) { E7CALL(); return 0; }
static int s_n_glScissor( void ) { E7CALL(); return 0; }
static int s_n_glDepthRangef( void ) { E7CALL(); return 0; }
static int s_n_glTexEnvi( void ) { E7CALL(); return 0; }
static int s_n_glBlendColor( void ) { E7CALL(); return 0; }
static int s_n_glStencilFunc( void ) { E7CALL(); return 0; }
static int s_n_glFlush( void ) { E7CALL(); return 0; }
void *e7host_gl_proc( const char *name )
{
	static const struct { const char *name; void *f; } special[] = {
		{ "glDrawArrays", s_glDrawArrays }, { "glDrawElements", s_glDrawElements },
		{ "glVertexAttribPointer", s_glVertexAttribPointer },
		{ "glEnableVertexAttribArray", s_glEnableVertexAttribArray },
		{ "glDisableVertexAttribArray", s_glDisableVertexAttribArray },
		{ "glBindBuffer", s_glBindBuffer }, { "glBufferData", s_glBufferData }, { "glBufferSubData", s_glBufferSubData },
		{ "glTexImage2D", s_glTexImage2D }, { "glTexSubImage2D", s_glTexSubImage2D },
		{ "glCompressedTexImage2D", s_glCompressedTexImage2D },
		{ "glGenTextures", s_glGenTextures }, { "glGenBuffers", gen }, { "glGenFramebuffers", gen },
		{ "glGenRenderbuffers", gen }, { "glCreateShader", s_glCreate }, { "glCreateProgram", s_glCreate },
		{ "glGetUniformLocation", s_glGetLocation }, { "glGetAttribLocation", s_glGetLocation },
		{ "glCheckFramebufferStatus", s_glCheckFramebufferStatus }, { "glGetString", s_glGetString },
		{ "glGetIntegerv", s_glGetIntegerv }, { "glGetFloatv", s_glGetFloatv }, { "glGetBooleanv", s_glGetBooleanv },
		{ "glGetShaderiv", s_glGetiv }, { "glGetProgramiv", s_glGetiv },
		{ "glGetShaderInfoLog", s_glGetInfoLog }, { "glGetProgramInfoLog", s_glGetInfoLog },
		{ "glReadPixels", s_glReadPixels },
		{ "glEnable", s_glEnable }, { "glDisable", s_glDisable }, { "glIsEnabled", s_glIsEnabled },
		{ "glTexParameteri", s_glTexParameteri }, { "glTexParameterf", s_glTexParameterf },
		{ "glTexParameteriv", s_glTexParameteriv }, { "glTexParameterfv", s_glTexParameterfv },
		{ "glPixelStorei", s_glPixelStorei }, { "glHint", s_glHint }, { "glBlendFunc", s_glBlendFunc },
		{ "glActiveTexture", s_glActiveTexture }, { "glClear", s_glClear }, { "glFrontFace", s_glFrontFace },
		{ "glBlendEquation", s_glBlendEquation },
		{ "glUseProgram", s_n_glUseProgram },
		{ "glUniform1f", s_n_glUniform1f },
		{ "glUniform1i", s_n_glUniform1i },
		{ "glUniform4f", s_n_glUniform4f },
		{ "glUniform4fv", s_n_glUniform4fv },
		{ "glUniformMatrix4fv", s_n_glUniformMatrix4fv },
		{ "glDepthMask", s_n_glDepthMask },
		{ "glColorMask", s_n_glColorMask },
		{ "glPolygonOffset", s_n_glPolygonOffset },
		{ "glViewport", s_n_glViewport },
		{ "glScissor", s_n_glScissor },
		{ "glDepthRangef", s_n_glDepthRangef },
		{ "glTexEnvi", s_n_glTexEnvi },
		{ "glBlendColor", s_n_glBlendColor },
		{ "glStencilFunc", s_n_glStencilFunc },
		{ "glFlush", s_n_glFlush },
		{ "glDepthFunc", s_glDepthFunc }, { "glCullFace", s_glCullFace }, { "glBindTexture", s_glBindTexture },
	};
	unsigned i;
	for( i = 0; i < sizeof( special ) / sizeof( special[0] ); i++ )
		if( !strcmp( special[i].name, name ))
			return special[i].f;
	return (void *)s_generic;
}
