// Force-included (after symbian_gles2.h) into ImGui's sources for the E7 build.
// imgui_impl_opengl3 saves/restores vertex attribute state with
// glGetVertexAttribiv/Pointerv around its draw; each query stalls the
// VideoCore pipeline, and EKA2L1 doesn't implement them at all. The E7 backend
// already restores Fast3D's program and attributes after ImGui
// (e7_gl_foreign_end), so hand back a neutral state instead.
#ifdef __cplusplus
#include <GLES2/gl2.h>
static inline void e7_get_vertex_attribiv(GLuint, GLenum pname, GLint* out) {
    *out = (pname == GL_VERTEX_ATTRIB_ARRAY_SIZE) ? 4 : (pname == GL_VERTEX_ATTRIB_ARRAY_TYPE) ? GL_FLOAT : 0;
}
static inline void e7_get_vertex_attrib_pointerv(GLuint, GLenum, GLvoid** out) {
    *out = 0;
}
#define glGetVertexAttribiv e7_get_vertex_attribiv
#define glGetVertexAttribPointerv e7_get_vertex_attrib_pointerv
#endif
