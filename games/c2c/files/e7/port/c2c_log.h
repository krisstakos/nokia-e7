/* c2c E7/host port: stand-in for the few SDL logging calls the game code makes
   (the PC build used SDL2 only for logging and loading psx.dll). */
#ifndef C2C_LOG_H
#define C2C_LOG_H
#ifdef __cplusplus
extern "C" {
#endif
enum { SDL_LOG_CATEGORY_APPLICATION = 0, SDL_LOG_CATEGORY_CUSTOM = 19 };
enum { C2C_LOG_DEBUG = 0, C2C_LOG_INFO, C2C_LOG_ERROR, C2C_LOG_CRITICAL };
void c2c_log(int level, int category, const char *fmt, ...)
#ifdef __GNUC__
    __attribute__((format(printf, 3, 4)))
#endif
    ;
#define SDL_LogError(cat, ...)    c2c_log(C2C_LOG_ERROR, cat, __VA_ARGS__)
#define SDL_LogCritical(cat, ...) c2c_log(C2C_LOG_CRITICAL, cat, __VA_ARGS__)
#define SDL_LogDebug(cat, ...)    c2c_log(C2C_LOG_DEBUG, cat, __VA_ARGS__)
#define SDL_LogInfo(cat, ...)     c2c_log(C2C_LOG_INFO, cat, __VA_ARGS__)
/* src/pcsx.c loads psx.dll through SDL; here it is linked in */
void *c2c_plugin_sym(const char *lib, const char *sym);
#define SDL_LoadObject(name) ((void *)(name))
#define SDL_LoadFunction(lib, name) c2c_plugin_sym((const char *)(lib), name)
#ifdef __cplusplus
}
#endif
#endif
