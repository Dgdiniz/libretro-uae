#ifndef SAVEDISK_H
#define SAVEDISK_H

#include <stdbool.h>

/* What a game writes on its floppies, kept in the save directory while the
 * files the player gave are never written (see savedisk.c). */

/* Where the images are kept, and where the drives have theirs meanwhile. */
void savedisk_set_directories(const char *save_directory, const char *work_directory);

/* The image the drives write in place of this disk, which the first write
 * makes; NULL for a disk that is written itself, one of the core's own save
 * disks, or one that cannot be read. */
const char *savedisk_path(const char *disk);

/* Whether this disk is one whose writes go to such an image. */
bool savedisk_covers(const char *disk);

/* Whether what was kept of this disk does not open. */
bool savedisk_is_damaged(const char *disk);

/* Puts what earlier sessions kept where the drives look for it. For the
 * machine's first frame: a frontend may lay the saves down once the game is
 * loaded. A disk met after it gets its own at once. */
void savedisk_bring_back(void);

/* A drive wrote on this disk. */
void savedisk_written(const char *disk);

/* For what is written on hard disks (savehdf.c), kept in the same folder and
 * at the same moments. */
const char *savedisk_folder(void);
void savedisk_note_write(void);

/* Once a frame: whether it is time to keep what was written. */
bool savedisk_due(void);

/* Keeps what was written since the last time. */
bool savedisk_store(void);

/* The same, and forgets every disk. */
void savedisk_reset(void);

#endif /* SAVEDISK_H */
