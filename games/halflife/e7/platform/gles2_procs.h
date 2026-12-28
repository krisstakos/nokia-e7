/* The GL entry points ref_gl (with gl2_shim) may look up on the E7, as
 * X-macros, shared by vid_e7.c (GL_GetProcAddress), the Qt frontend (real
 * libGLESv2 functions) and the profiler (counting stubs).
 *
 * E7_GLES2: OpenGL ES 2.0 core, all of it. Nothing else is offered: no
 * extensions, so ref_gl/gl2_shim pick their plain ES 2.0 paths (client-side
 * vertex arrays, no VAO / MapBufferRange) the same way on the phone and in
 * the profiler.
 *
 * E7_GL1_NOOP: the rest of ref_gl's "OpenGL 1.1.0" table (desktop GL 1.x
 * calls ES 2.0 lacks). gl2_shim replaces most of them (glBegin, matrices...)
 * right after; the few it doesn't emulate stay a no-op (on ARM any
 * call may go to a function that ignores its arguments and returns 0), the
 * way Android's eglGetProcAddress hands out stubs for unknown names. */
#ifndef E7_GLES2
#define E7_GLES2( name )
#endif
#ifndef E7_GL1_NOOP
#define E7_GL1_NOOP( name )
#endif

E7_GLES2( glActiveTexture ) E7_GLES2( glAttachShader ) E7_GLES2( glBindAttribLocation ) E7_GLES2( glBindBuffer )
E7_GLES2( glBindFramebuffer ) E7_GLES2( glBindRenderbuffer ) E7_GLES2( glBindTexture ) E7_GLES2( glBlendColor )
E7_GLES2( glBlendEquation ) E7_GLES2( glBlendEquationSeparate ) E7_GLES2( glBlendFunc ) E7_GLES2( glBlendFuncSeparate )
E7_GLES2( glBufferData ) E7_GLES2( glBufferSubData ) E7_GLES2( glCheckFramebufferStatus ) E7_GLES2( glClear )
E7_GLES2( glClearColor ) E7_GLES2( glClearDepthf ) E7_GLES2( glClearStencil ) E7_GLES2( glColorMask )
E7_GLES2( glCompileShader ) E7_GLES2( glCompressedTexImage2D ) E7_GLES2( glCompressedTexSubImage2D )
E7_GLES2( glCopyTexImage2D ) E7_GLES2( glCopyTexSubImage2D ) E7_GLES2( glCreateProgram ) E7_GLES2( glCreateShader )
E7_GLES2( glCullFace ) E7_GLES2( glDeleteBuffers ) E7_GLES2( glDeleteFramebuffers ) E7_GLES2( glDeleteProgram )
E7_GLES2( glDeleteRenderbuffers ) E7_GLES2( glDeleteShader ) E7_GLES2( glDeleteTextures ) E7_GLES2( glDepthFunc )
E7_GLES2( glDepthMask ) E7_GLES2( glDepthRangef ) E7_GLES2( glDetachShader ) E7_GLES2( glDisable )
E7_GLES2( glDisableVertexAttribArray ) E7_GLES2( glDrawArrays ) E7_GLES2( glDrawElements ) E7_GLES2( glEnable )
E7_GLES2( glEnableVertexAttribArray ) E7_GLES2( glFinish ) E7_GLES2( glFlush ) E7_GLES2( glFramebufferRenderbuffer )
E7_GLES2( glFramebufferTexture2D ) E7_GLES2( glFrontFace ) E7_GLES2( glGenBuffers ) E7_GLES2( glGenerateMipmap )
E7_GLES2( glGenFramebuffers ) E7_GLES2( glGenRenderbuffers ) E7_GLES2( glGenTextures ) E7_GLES2( glGetActiveAttrib )
E7_GLES2( glGetActiveUniform ) E7_GLES2( glGetAttachedShaders ) E7_GLES2( glGetAttribLocation ) E7_GLES2( glGetBooleanv )
E7_GLES2( glGetBufferParameteriv ) E7_GLES2( glGetError ) E7_GLES2( glGetFloatv )
E7_GLES2( glGetFramebufferAttachmentParameteriv ) E7_GLES2( glGetIntegerv ) E7_GLES2( glGetProgramiv )
E7_GLES2( glGetProgramInfoLog ) E7_GLES2( glGetRenderbufferParameteriv ) E7_GLES2( glGetShaderiv )
E7_GLES2( glGetShaderInfoLog ) E7_GLES2( glGetShaderPrecisionFormat ) E7_GLES2( glGetShaderSource ) E7_GLES2( glGetString )
E7_GLES2( glGetTexParameterfv ) E7_GLES2( glGetTexParameteriv ) E7_GLES2( glGetUniformfv ) E7_GLES2( glGetUniformiv )
E7_GLES2( glGetUniformLocation ) E7_GLES2( glGetVertexAttribfv ) E7_GLES2( glGetVertexAttribiv )
E7_GLES2( glGetVertexAttribPointerv ) E7_GLES2( glHint ) E7_GLES2( glIsBuffer ) E7_GLES2( glIsEnabled )
E7_GLES2( glIsFramebuffer ) E7_GLES2( glIsProgram ) E7_GLES2( glIsRenderbuffer ) E7_GLES2( glIsShader ) E7_GLES2( glIsTexture )
E7_GLES2( glLineWidth ) E7_GLES2( glLinkProgram ) E7_GLES2( glPixelStorei ) E7_GLES2( glPolygonOffset ) E7_GLES2( glReadPixels )
E7_GLES2( glReleaseShaderCompiler ) E7_GLES2( glRenderbufferStorage ) E7_GLES2( glSampleCoverage ) E7_GLES2( glScissor )
E7_GLES2( glShaderBinary ) E7_GLES2( glShaderSource ) E7_GLES2( glStencilFunc ) E7_GLES2( glStencilFuncSeparate )
E7_GLES2( glStencilMask ) E7_GLES2( glStencilMaskSeparate ) E7_GLES2( glStencilOp ) E7_GLES2( glStencilOpSeparate )
E7_GLES2( glTexImage2D ) E7_GLES2( glTexParameterf ) E7_GLES2( glTexParameterfv ) E7_GLES2( glTexParameteri )
E7_GLES2( glTexParameteriv ) E7_GLES2( glTexSubImage2D ) E7_GLES2( glUniform1f ) E7_GLES2( glUniform1fv ) E7_GLES2( glUniform1i )
E7_GLES2( glUniform1iv ) E7_GLES2( glUniform2f ) E7_GLES2( glUniform2fv ) E7_GLES2( glUniform2i ) E7_GLES2( glUniform2iv )
E7_GLES2( glUniform3f ) E7_GLES2( glUniform3fv ) E7_GLES2( glUniform3i ) E7_GLES2( glUniform3iv ) E7_GLES2( glUniform4f )
E7_GLES2( glUniform4fv ) E7_GLES2( glUniform4i ) E7_GLES2( glUniform4iv ) E7_GLES2( glUniformMatrix2fv )
E7_GLES2( glUniformMatrix3fv ) E7_GLES2( glUniformMatrix4fv ) E7_GLES2( glUseProgram ) E7_GLES2( glValidateProgram )
E7_GLES2( glVertexAttrib1f ) E7_GLES2( glVertexAttrib1fv ) E7_GLES2( glVertexAttrib2f ) E7_GLES2( glVertexAttrib2fv )
E7_GLES2( glVertexAttrib3f ) E7_GLES2( glVertexAttrib3fv ) E7_GLES2( glVertexAttrib4f ) E7_GLES2( glVertexAttrib4fv )
E7_GLES2( glVertexAttribPointer ) E7_GLES2( glViewport )

E7_GL1_NOOP( glAlphaFunc ) E7_GL1_NOOP( glDrawBuffer ) E7_GL1_NOOP( glReadBuffer ) E7_GL1_NOOP( glAccum )
E7_GL1_NOOP( glEnableClientState ) E7_GL1_NOOP( glDisableClientState ) E7_GL1_NOOP( glGetDoublev )
E7_GL1_NOOP( glClearDepth ) E7_GL1_NOOP( glDepthRange ) E7_GL1_NOOP( glIndexPointer ) E7_GL1_NOOP( glVertexPointer )
E7_GL1_NOOP( glNormalPointer ) E7_GL1_NOOP( glColorPointer ) E7_GL1_NOOP( glTexCoordPointer )
E7_GL1_NOOP( glArrayElement ) E7_GL1_NOOP( glColor3f ) E7_GL1_NOOP( glColor3fv ) E7_GL1_NOOP( glColor4f )
E7_GL1_NOOP( glColor4fv ) E7_GL1_NOOP( glColor3ub ) E7_GL1_NOOP( glColor4ub ) E7_GL1_NOOP( glColor4ubv )
E7_GL1_NOOP( glTexCoord1f ) E7_GL1_NOOP( glTexCoord2f ) E7_GL1_NOOP( glTexCoord3f ) E7_GL1_NOOP( glTexCoord4f )
E7_GL1_NOOP( glTexCoord1fv ) E7_GL1_NOOP( glTexCoord2fv ) E7_GL1_NOOP( glTexCoord3fv ) E7_GL1_NOOP( glTexCoord4fv )
E7_GL1_NOOP( glTexGenf ) E7_GL1_NOOP( glTexGenfv ) E7_GL1_NOOP( glTexGeni ) E7_GL1_NOOP( glVertex2f )
E7_GL1_NOOP( glVertex3f ) E7_GL1_NOOP( glVertex3fv ) E7_GL1_NOOP( glNormal3f ) E7_GL1_NOOP( glNormal3fv )
E7_GL1_NOOP( glBegin ) E7_GL1_NOOP( glEnd ) E7_GL1_NOOP( glPointSize ) E7_GL1_NOOP( glMatrixMode )
E7_GL1_NOOP( glOrtho ) E7_GL1_NOOP( glRasterPos2f ) E7_GL1_NOOP( glFrustum ) E7_GL1_NOOP( glPushMatrix )
E7_GL1_NOOP( glPopMatrix ) E7_GL1_NOOP( glPushAttrib ) E7_GL1_NOOP( glPopAttrib ) E7_GL1_NOOP( glLoadIdentity )
E7_GL1_NOOP( glLoadMatrixd ) E7_GL1_NOOP( glLoadMatrixf ) E7_GL1_NOOP( glMultMatrixd ) E7_GL1_NOOP( glMultMatrixf )
E7_GL1_NOOP( glRotated ) E7_GL1_NOOP( glRotatef ) E7_GL1_NOOP( glScaled ) E7_GL1_NOOP( glScalef )
E7_GL1_NOOP( glTranslated ) E7_GL1_NOOP( glTranslatef ) E7_GL1_NOOP( glDrawPixels ) E7_GL1_NOOP( glIsList )
E7_GL1_NOOP( glTexEnvf ) E7_GL1_NOOP( glTexEnvfv ) E7_GL1_NOOP( glTexEnvi ) E7_GL1_NOOP( glPixelStoref )
E7_GL1_NOOP( glTexImage1D ) E7_GL1_NOOP( glTexSubImage1D ) E7_GL1_NOOP( glCopyTexImage1D )
E7_GL1_NOOP( glCopyTexSubImage1D ) E7_GL1_NOOP( glGetTexImage ) E7_GL1_NOOP( glGetTexEnviv )
E7_GL1_NOOP( glPolygonMode ) E7_GL1_NOOP( glPolygonStipple ) E7_GL1_NOOP( glClipPlane ) E7_GL1_NOOP( glGetClipPlane )
E7_GL1_NOOP( glShadeModel ) E7_GL1_NOOP( glGetTexLevelParameteriv ) E7_GL1_NOOP( glGetTexLevelParameterfv )
E7_GL1_NOOP( glFogfv ) E7_GL1_NOOP( glFogf ) E7_GL1_NOOP( glFogi )

#undef E7_GLES2
#undef E7_GL1_NOOP
