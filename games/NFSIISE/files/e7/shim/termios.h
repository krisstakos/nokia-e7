/* Open C has no termios: the game's serial ports (modem/null-modem link) don't exist on the phone. */
#ifndef E7_TERMIOS_H
#define E7_TERMIOS_H
#include <string.h>
struct termios { unsigned c_iflag, c_oflag, c_cflag, c_lflag; unsigned char c_cc[32]; };
#define B9600 13
#define CS8 060
#define CLOCAL 04000
#define CREAD 0200
#define TCSANOW 0
#define TCOFLUSH 1
#define TCIFLUSH 0
#define IGNBRK 1
static inline int cfsetospeed(struct termios *t, int s) { return 0; }
static inline int cfsetispeed(struct termios *t, int s) { return 0; }
static inline int tcsetattr(int fd, int a, const struct termios *t) { return -1; }
static inline int tcflush(int fd, int q) { return 0; }
static inline int tcdrain(int fd) { return 0; }
#endif
