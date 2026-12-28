/* Per-section frame timing for the E7 perf meter (perf=1 in e7.ini): the game
 * side marks section boundaries / adds durations, the frontend averages them
 * over 30 frames into perf.log. Cheap enough to leave in. */
#ifndef E7_TIMING_H
#define E7_TIMING_H
#ifdef __cplusplus
extern "C" {
#endif
enum {
    /* consecutive marks: section k runs from mark k to mark k+1 */
    E7T_MARK_FRAME = 0, E7T_MARK_GUI, E7T_MARK_RUN, E7T_MARK_RUN_END, E7T_MARK_GUI_END,
    E7T_MARK_AUDIO_WAIT, E7T_MARK_AUDIO_DONE, E7T_NMARKS
};
enum {
    /* durations added directly */
    E7T_AUDIO_THREAD = 0, /* RunAudioFrame on the audio thread */
    E7T_GL_DRAW,          /* glBufferData + glDrawArrays in Fast3D's flush */
    E7T_TEX_UPLOAD,       /* glTexImage2D of decoded N64 textures */
    E7T_PRESENT,          /* frontend presentFrame (overlay, glFinish, swap) */
    E7T_GL_UPLOAD,        /* all of Fast3D's DrawTriangles: state, uniforms, vertices, draw */
    E7T_GL_DRAWCALL,      /* ClearDepthRegion (glIsEnabled/glGet + clear) */
    /* call counts only */
    E7T_C_BIND, E7T_C_ACTIVE, E7T_C_SAMPLER, E7T_C_PROGRAM, E7T_C_UNIFORM,
    E7T_C_VIEWPORT, E7T_C_SCISSOR, E7T_C_FBO, E7T_C_BLEND, E7T_C_DEPTH,
    E7T_NDUR
};
void e7t_mark(int mark);
void e7t_add(int slot, double ms);
void e7t_count(int slot); /* E7T_GL_DRAW / E7T_TEX_UPLOAD call counts */
double e7_now_ms(void);
#ifdef __cplusplus
}
#endif
#endif
