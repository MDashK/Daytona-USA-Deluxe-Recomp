/* le_world.h — force-included into every unit of the little-endian world
 * (xbox360/build.py; memory accesses byte-reversed by tools/leswap.py).
 *
 * C library calls that write through a pointer into the caller's memory
 * would store a native (big-endian) value there; these go through
 * runtime/host.c, which stores little-endian on the 360. */
#ifndef LE_WORLD_H
#define LE_WORLD_H
long host_strtol(const char *s, char **end, int base);
unsigned long host_strtoul(const char *s, char **end, int base);
#define strtol host_strtol
#define strtoul host_strtoul
#endif
