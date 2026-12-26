/* What a game writes on its floppies.
 *
 * With "Floppy Write Redirect" on, the files the player gave are never
 * written. The drives write whole tracks, as the game made them, to a save
 * image of the disk: WinUAE's own, an extended ADF where only the tracks that
 * were written hold anything, read in place of the disk's from then on.
 *
 * While the core runs that image is a file of some 2 MB in the temporary
 * folder. What is kept is "disks/<hash>-<size>.adf.gz" in the save directory,
 * a few kilobytes, written about a second after the game's last write and as
 * the game closes. It is named after the bytes of the disk's own file, so it
 * follows the disk under any name, out of any archive, and is never read for
 * another one. The same tracks are always the same file. */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libretro.h"
#include "file/file_path.h"
#include "deps/libz/zlib.h"

#include "savedisk.h"
#include "savehdf.h"

extern retro_log_printf_t log_cb;

#define PATH_SIZE   1200
#define CHUNK       65536
/* The head of an extended ADF: its name, a count of tracks and 12 bytes for
 * each, the length of its room in the file in the second four. */
#define HEAD        12
#define TRACK_HEAD  12
#define TRACKS_MAX  (2 * 83)
/* In frames: what was written is kept after a second with no more of it, and
 * every five seconds while a game goes on writing. */
#define QUIET       50
#define WAIT        250

struct save_disk
{
   struct save_disk *next;
   uint64_t hash;          /* of the bytes of the disk's file */
   unsigned long size;
   unsigned twin;          /* 1, or its place among disks of the same bytes */
   bool looked;            /* for what an earlier session kept */
   bool damaged;           /* and it does not open */
   bool unkept;            /* written since it was last kept */
   char path[PATH_SIZE];   /* the disk's file */
   char work[PATH_SIZE];   /* the image the drives write */
   char kept[PATH_SIZE];
};

static struct save_disk *disks;
static char save_folder[PATH_SIZE];   /* the save directory itself */
static char kept_folder[PATH_SIZE];
static char work_folder[PATH_SIZE];
static bool begun;                    /* the machine's first frame has come */
static bool written;
static unsigned quiet;
static unsigned waited;

void savedisk_set_directories(const char *save_directory, const char *work_directory)
{
   snprintf(save_folder, sizeof(save_folder), "%s", save_directory);
   snprintf(kept_folder, sizeof(kept_folder), "%s/disks", save_directory);
   snprintf(work_folder, sizeof(work_folder), "%s", work_directory);
}

const char *savedisk_folder(void)
{
   return kept_folder;
}

bool savedisk_covers(const char *disk)
{
   const char *slash = disk ? find_last_slash(disk) : NULL;
   size_t folder     = strlen(save_folder);

   if (!folder || !slash || strlen(disk) >= PATH_SIZE)
      return false;
   return (size_t)(slash - disk) != folder || strncmp(disk, save_folder, folder);
}

/* FNV-1a. */
static bool read_disk(const char *path, uint64_t *hash, unsigned long *size)
{
   static uint8_t bytes[CHUNK];
   size_t n, i;
   FILE *f = fopen(path, "rb");

   if (!f)
      return false;
   *hash = 0xcbf29ce484222325ULL;
   *size = 0;
   while ((n = fread(bytes, 1, sizeof(bytes), f)) > 0)
   {
      for (i = 0; i < n; i++)
         *hash = (*hash ^ bytes[i]) * 0x100000001b3ULL;
      *size += (unsigned long)n;
   }
   fclose(f);
   return *size > 0;
}

/* Whether the image says, in its head, that it is as long as it is. */
static bool is_whole(const uint8_t *head, size_t have, unsigned long size)
{
   unsigned tracks, i;
   unsigned long needs;

   if (have < HEAD || memcmp(head, "UAE-1ADF", 8))
      return false;
   tracks = head[10] * 256 + head[11];
   needs  = HEAD + tracks * TRACK_HEAD;
   if (!tracks || tracks > TRACKS_MAX || have < needs)
      return false;
   for (i = 0; i < tracks; i++)
   {
      const uint8_t *track = head + HEAD + i * TRACK_HEAD;
      needs += ((unsigned long)track[5] << 16) + (track[6] << 8) + track[7];
   }
   return size == needs;
}

static bool unpack(const char *from, const char *to)
{
   static uint8_t bytes[CHUNK], head[HEAD + TRACKS_MAX * TRACK_HEAD];
   size_t have        = 0;
   unsigned long size = 0;
   int n              = 0;
   gzFile in          = gzopen(from, "rb");
   FILE *out          = in ? fopen(to, "wb") : NULL;
   bool ok            = out != NULL;

   while (ok && (n = gzread(in, bytes, sizeof(bytes))) > 0)
   {
      if (have < sizeof(head))
      {
         size_t more = sizeof(head) - have < (size_t)n ? sizeof(head) - have : (size_t)n;
         memcpy(head + have, bytes, more);
         have += more;
      }
      size += (unsigned long)n;
      ok    = fwrite(bytes, 1, (size_t)n, out) == (size_t)n;
   }
   /* The end of the file tells one cut short or with other bytes in it. */
   if (in && gzclose(in) != Z_OK)
      ok = false;
   if (out && fclose(out) != 0)
      ok = false;
   ok = ok && n == 0 && is_whole(head, have, size);
   if (!ok)
      remove(to);
   return ok;
}

/* Beside the old file and then in its place, so that one cut short leaves the
 * old one. */
static bool pack(const char *from, const char *to)
{
   static uint8_t bytes[CHUNK];
   char fresh[PATH_SIZE + 4];
   size_t n;
   FILE *in = fopen(from, "rb");
   gzFile out;
   bool ok  = true;

   if (!in)
      return false;
   snprintf(fresh, sizeof(fresh), "%s.new", to);
   path_mkdir(kept_folder);
   if (!(out = gzopen(fresh, "wb")))
   {
      fclose(in);
      return false;
   }
   while (ok && (n = fread(bytes, 1, sizeof(bytes), in)) > 0)
      ok = gzwrite(out, bytes, (unsigned)n) == (int)n;
   fclose(in);
   if (gzclose(out) != Z_OK)
      ok = false;
   if (ok)
   {
      remove(to);
      ok = rename(fresh, to) == 0;
   }
   if (!ok)
      remove(fresh);
   return ok;
}

static void look_for_kept(struct save_disk *d)
{
   d->looked = true;
   if (!path_is_valid(d->kept) || unpack(d->kept, d->work))
      return;
   d->damaged = true;
   log_cb(RETRO_LOG_ERROR, "%s is not the image of a disk a game wrote on: "
         "it is left as it is, and the disk is write-protected.\n", d->kept);
}

static struct save_disk *known(const char *path)
{
   struct save_disk *d;

   for (d = disks; path && d; d = d->next)
      if (!strcmp(d->path, path))
         return d;
   return NULL;
}

static bool keep(struct save_disk *d)
{
   if (!d->unkept || d->damaged)
      return true;
   if (!pack(d->work, d->kept))
      return false;
   d->unkept = false;
   return true;
}

const char *savedisk_path(const char *disk)
{
   struct save_disk *d, **last;
   uint64_t hash;
   unsigned long size;
   unsigned twin = 1;
   char name[64];

   if (!savedisk_covers(disk) || !read_disk(disk, &hash, &size))
      return NULL;
   if ((d = known(disk)))
   {
      if (d->hash == hash && d->size == size)
         return d->work;
      /* Another disk under the name of one met before. */
      keep(d);
      for (last = &disks; *last != d; last = &(*last)->next);
      *last = d->next;
      remove(d->work);
      free(d);
   }

   /* Disks of the same bytes, two blank ones of a set say, are told apart by
    * the order they are met in. */
   for (last = &disks; *last; )
      if ((*last)->hash == hash && (*last)->size == size && (*last)->twin == twin)
      {
         twin++;
         last = &disks;
      }
      else
         last = &(*last)->next;
   if (!(d = calloc(1, sizeof(*d))))
      return NULL;
   d->hash = hash;
   d->size = size;
   d->twin = twin;
   snprintf(name, sizeof(name), "%08lx%08lx-%lu", (unsigned long)(hash >> 32),
         (unsigned long)(hash & 0xffffffffUL), size);
   if (twin > 1)
      snprintf(name + strlen(name), sizeof(name) - strlen(name), "-%u", twin);
   if (     snprintf(d->path, sizeof(d->path), "%s", disk) >= (int)sizeof(d->path)
         || snprintf(d->work, sizeof(d->work), "%s/%s.adf", work_folder, name) >= (int)sizeof(d->work)
         || snprintf(d->kept, sizeof(d->kept), "%s/%s.adf.gz", kept_folder, name) >= (int)sizeof(d->kept))
   {
      free(d);
      return NULL;
   }
   *last = d;
   path_mkdir(work_folder);
   /* One a session that never closed left there. */
   remove(d->work);
   if (begun)
      look_for_kept(d);
   return d->work;
}

bool savedisk_is_damaged(const char *disk)
{
   struct save_disk *d = known(disk);
   return d && d->damaged;
}

void savedisk_bring_back(void)
{
   struct save_disk *d;

   begun = true;
   for (d = disks; d; d = d->next)
      if (!d->looked)
         look_for_kept(d);
   savehdf_bring_back();
}

void savedisk_note_write(void)
{
   written = true;
   quiet   = 0;
}

void savedisk_written(const char *disk)
{
   struct save_disk *d = known(disk);

   if (!d)
      return;
   d->unkept = true;
   savedisk_note_write();
}

bool savedisk_due(void)
{
   unsigned more;

   if (!written)
      return false;
   quiet++;
   waited++;
   /* All that was written on a hard disk is packed again every time, which
    * may be megabytes: the more there is, the less often. */
   more = savehdf_held() / 64;
   return quiet >= QUIET + more || waited >= WAIT + more;
}

bool savedisk_store(void)
{
   struct save_disk *d;
   bool ok = true;

   written = false;
   quiet   = 0;
   waited  = 0;
   for (d = disks; d; d = d->next)
      if (!keep(d))
         ok = false;
   if (!savehdf_store())
      ok = false;
   return ok;
}

void savedisk_reset(void)
{
   savedisk_store();
   while (disks)
   {
      struct save_disk *next = disks->next;
      remove(disks->work);
      free(disks);
      disks = next;
   }
   begun = false;
   savehdf_reset();
}
