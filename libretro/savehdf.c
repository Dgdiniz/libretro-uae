/* What a game writes on a hard disk image.
 *
 * With "Floppy Write Redirect" on, the image the player gave is never written,
 * as a floppy is not (savedisk.c). The sectors the Amiga writes are held in
 * memory, and read from there in place of the image's. What is kept is those
 * alone, "disks/<hash>-<size>.hdf.gz" in the save directory, beside the
 * floppies' and at the same moments: a second after the last write, and as the
 * game closes. It is named after the bytes of the image's own file, so it
 * follows the image under any name and is never laid over another one, whose
 * files it would tear. */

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
#define SECTOR      512
/* The sectors each piece of memory holds. */
#define PIECE       128
/* The kept file: this name, how many sectors the image has, and then runs of
 * them in order, each the first one, how many, and their bytes; the last run
 * has none. Numbers are of four bytes, high byte first. */
#define NAME        "UAEHDW-1"
#define NAME_SIZE   8

struct save_hdf
{
   struct save_hdf *next;
   uint64_t hash;           /* of the bytes of the image's file */
   uint64_t size;
   unsigned twin;           /* 1, or its place among images of the same bytes */
   uint32_t sectors;
   uint32_t *place;         /* of each sector among those held, from 1; 0 for one not written */
   uint8_t **pieces;
   uint32_t held;
   bool looked;             /* for what an earlier session kept */
   bool damaged;            /* and it does not open */
   bool unkept;             /* written since it was last kept */
   char path[PATH_SIZE];
   char kept[PATH_SIZE];
};

static struct save_hdf *images;
static bool begun;          /* the machine's first frame has come */

/* FNV-1a by eight bytes at a time, since an image may have gigabytes: what
 * the product takes to the high half is folded back, or the last bytes of the
 * eight would tell in the high bits alone. */
static bool read_image(const char *path, uint64_t *hash, uint64_t *size)
{
   static uint8_t bytes[CHUNK];
   size_t n, i;
   unsigned k;
   bool varies = false;
   FILE *f     = fopen(path, "rb");

   if (!f)
      return false;
   *hash = 0xcbf29ce484222325ULL;
   *size = 0;
   while ((n = fread(bytes, 1, sizeof(bytes), f)) > 0)
   {
      /* An image that grows as it is written (a dynamic VHD) has sectors its
       * file has not: it is written itself, as before. */
      if (!*size && n >= 8 && !memcmp(bytes, "conectix", 8))
         varies = true;
      *size += n;
      for (; n % 8; n++)
         bytes[n] = 0;
      for (i = 0; i < n; i += 8)
      {
         uint64_t eight = 0;
         for (k = 0; k < 8; k++)
            eight |= (uint64_t)bytes[i + k] << (8 * k);
         *hash  = (*hash ^ eight) * 0x100000001b3ULL;
         *hash ^= *hash >> 32;
      }
   }
   fclose(f);
   return *size > 0 && !varies;
}

static void forget_sectors(struct save_hdf *d)
{
   uint32_t i;

   for (i = 0; d->pieces && i < (d->held + PIECE - 1) / PIECE; i++)
      free(d->pieces[i]);
   free(d->pieces);
   free(d->place);
   d->pieces = NULL;
   d->place  = NULL;
   d->held   = 0;
}

static uint8_t *held_sector(const struct save_hdf *d, uint32_t sector)
{
   uint32_t place = d->place ? d->place[sector] : 0;
   return place ? d->pieces[(place - 1) / PIECE] + (place - 1) % PIECE * SECTOR : NULL;
}

/* Room for a sector that has not been written yet. */
static uint8_t *hold_sector(struct save_hdf *d, uint32_t sector)
{
   if (!d->place && !(d->place = calloc(d->sectors, sizeof(*d->place))))
      return NULL;
   if (d->held % PIECE == 0)
   {
      uint32_t count   = d->held / PIECE;
      uint8_t **pieces = realloc(d->pieces, (count + 1) * sizeof(*pieces));

      if (!pieces)
         return NULL;
      d->pieces = pieces;
      if (!(d->pieces[count] = malloc(PIECE * SECTOR)))
         return NULL;
   }
   d->place[sector] = ++d->held;
   return held_sector(d, sector);
}

static bool put_number(gzFile f, uint32_t n)
{
   uint8_t b[4] = { (uint8_t)(n >> 24), (uint8_t)(n >> 16), (uint8_t)(n >> 8), (uint8_t)n };
   return gzwrite(f, b, 4) == 4;
}

static bool get_number(gzFile f, uint32_t *n)
{
   uint8_t b[4];
   if (gzread(f, b, 4) != 4)
      return false;
   *n = (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
   return true;
}

static bool unpack(struct save_hdf *d)
{
   char name[NAME_SIZE];
   uint32_t sectors, first, count, next = 0;
   uint8_t past;
   gzFile f = gzopen(d->kept, "rb");
   bool ok  = f && gzread(f, name, NAME_SIZE) == NAME_SIZE && !memcmp(name, NAME, NAME_SIZE)
         && get_number(f, &sectors) && sectors == d->sectors;

   while (ok && (ok = get_number(f, &first) && get_number(f, &count)) && count)
   {
      ok = first >= next && first < sectors && count <= sectors - first;
      for (next = first; ok && next < first + count; next++)
      {
         uint8_t *bytes = hold_sector(d, next);
         ok = bytes && gzread(f, bytes, SECTOR) == SECTOR;
      }
   }
   /* The end of the file tells one cut short or with other bytes in it. */
   ok = ok && gzread(f, &past, 1) == 0;
   if (f && gzclose(f) != Z_OK)
      ok = false;
   if (!ok)
      forget_sectors(d);
   return ok;
}

/* Beside the old file and then in its place, so that one cut short leaves the
 * old one. */
static bool pack(const struct save_hdf *d)
{
   char fresh[PATH_SIZE + 4];
   uint32_t first, next;
   gzFile f;
   bool ok;

   snprintf(fresh, sizeof(fresh), "%s.new", d->kept);
   path_mkdir(savedisk_folder());
   if (!(f = gzopen(fresh, "wb1")))
      return false;
   ok = gzwrite(f, NAME, NAME_SIZE) == NAME_SIZE && put_number(f, d->sectors);
   for (first = 0; ok && first < d->sectors; first = next)
   {
      for (next = first; next < d->sectors && d->place[next]; next++);
      if (next == first)
      {
         next++;
         continue;
      }
      ok = put_number(f, first) && put_number(f, next - first);
      for (; ok && first < next; first++)
         ok = gzwrite(f, held_sector(d, first), SECTOR) == SECTOR;
   }
   ok = ok && put_number(f, d->sectors) && put_number(f, 0);
   if (gzclose(f) != Z_OK)
      ok = false;
   if (ok)
   {
      remove(d->kept);
      ok = rename(fresh, d->kept) == 0;
   }
   if (!ok)
      remove(fresh);
   return ok;
}

static void look_for_kept(struct save_hdf *d)
{
   d->looked = true;
   if (!path_is_valid(d->kept) || unpack(d))
      return;
   d->damaged = true;
   log_cb(RETRO_LOG_ERROR, "%s is not what a game wrote on a hard disk: "
         "it is left as it is, and the disk is write-protected.\n", d->kept);
}

struct save_hdf *savehdf_open(const char *image, uint64_t bytes)
{
   struct save_hdf *d, **last;
   uint64_t hash, size;
   unsigned twin = 1;
   char name[64];

   /* The machine opens its disks again as it is reset. */
   for (d = images; d; d = d->next)
      if (!strcmp(d->path, image) && d->sectors == bytes / SECTOR)
         return d;
   if (!savedisk_covers(image) || bytes / SECTOR > UINT32_MAX - 1 || !read_image(image, &hash, &size))
      return NULL;

   for (last = &images; *last; last = &(*last)->next)
      if ((*last)->hash == hash && (*last)->size == size)
         twin++;
   if (!(d = calloc(1, sizeof(*d))))
      return NULL;
   d->hash    = hash;
   d->size    = size;
   d->twin    = twin;
   d->sectors = (uint32_t)(bytes / SECTOR);
   snprintf(name, sizeof(name), "%08lx%08lx-%llu", (unsigned long)(hash >> 32),
         (unsigned long)(hash & 0xffffffffUL), (unsigned long long)size);
   if (twin > 1)
      snprintf(name + strlen(name), sizeof(name) - strlen(name), "-%u", twin);
   if (     snprintf(d->path, sizeof(d->path), "%s", image) >= (int)sizeof(d->path)
         || snprintf(d->kept, sizeof(d->kept), "%s/%s.hdf.gz", savedisk_folder(), name) >= (int)sizeof(d->kept))
   {
      free(d);
      return NULL;
   }
   *last = d;
   if (begun)
      look_for_kept(d);
   return d;
}

bool savehdf_is_damaged(const struct save_hdf *d)
{
   return d && d->damaged;
}

void savehdf_read(const struct save_hdf *d, uint64_t offset, void *bytes, int length)
{
   uint8_t *to     = (uint8_t *)bytes;
   uint32_t sector = (uint32_t)(offset / SECTOR);

   for (; d && d->held && length >= SECTOR && sector < d->sectors; length -= SECTOR, to += SECTOR, sector++)
   {
      const uint8_t *held = held_sector(d, sector);
      if (held)
         memcpy(to, held, SECTOR);
   }
}

bool savehdf_write(struct save_hdf *d, uint64_t offset, const void *bytes, const void *was, int length)
{
   const uint8_t *from  = (const uint8_t *)bytes;
   const uint8_t *image = (const uint8_t *)was;
   uint32_t sector      = (uint32_t)(offset / SECTOR);
   bool changed         = false;

   if (d->damaged)
      return false;
   for (; length >= SECTOR && sector < d->sectors; length -= SECTOR, from += SECTOR, image += SECTOR, sector++)
   {
      uint8_t *held = held_sector(d, sector);

      if (!memcmp(from, held ? held : image, SECTOR))
         continue;
      if (!held && !(held = hold_sector(d, sector)))
         break;
      memcpy(held, from, SECTOR);
      changed = true;
   }
   if (changed)
   {
      d->unkept = true;
      savedisk_note_write();
   }
   return length == 0;
}

uint32_t savehdf_held(void)
{
   const struct save_hdf *d;
   uint32_t held = 0;

   for (d = images; d; d = d->next)
      held += d->held;
   return held;
}

void savehdf_bring_back(void)
{
   struct save_hdf *d;

   begun = true;
   for (d = images; d; d = d->next)
      if (!d->looked)
         look_for_kept(d);
}

bool savehdf_store(void)
{
   struct save_hdf *d;
   bool ok = true;

   for (d = images; d; d = d->next)
   {
      if (!d->unkept || d->damaged)
         continue;
      if (pack(d))
         d->unkept = false;
      else
         ok = false;
   }
   return ok;
}

void savehdf_reset(void)
{
   while (images)
   {
      struct save_hdf *next = images->next;
      forget_sectors(images);
      free(images);
      images = next;
   }
   begun = false;
}
