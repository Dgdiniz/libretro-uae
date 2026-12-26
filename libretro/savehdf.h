#ifndef SAVEHDF_H
#define SAVEHDF_H

#include <stdbool.h>
#include <stdint.h>

/* What a game writes on a hard disk image, kept in the save directory while
 * the image itself is never written (see savehdf.c). */

struct save_hdf;

/* The sectors written on this image, the same ones for as long as the content
 * is loaded; NULL for an image that is written itself: one of the core's own
 * in the save directory, one that grows, or one that cannot be read. */
struct save_hdf *savehdf_open(const char *image, uint64_t bytes);

/* Whether what was kept of this image does not open. */
bool savehdf_is_damaged(const struct save_hdf *d);

/* Puts the sectors that were written in place of the image's. */
void savehdf_read(const struct save_hdf *d, uint64_t offset, void *bytes, int length);

/* Takes what the Amiga writes, where the image has the bytes of "was". */
bool savehdf_write(struct save_hdf *d, uint64_t offset, const void *bytes, const void *was, int length);

/* How many sectors of 512 bytes are held, of every image. */
uint32_t savehdf_held(void);

/* What savedisk_bring_back, savedisk_store and savedisk_reset do, for these. */
void savehdf_bring_back(void);
bool savehdf_store(void);
void savehdf_reset(void);

#endif /* SAVEHDF_H */
