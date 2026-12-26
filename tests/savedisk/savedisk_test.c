/* Tests for libretro/savedisk.c: which image a disk's writes go to, what is
 * kept of it, when, and what is done with one that does not open. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "libretro.h"
#include "deps/libz/zlib.h"
#include "savedisk.h"

#define DISK   901120
#define TRACKS 166
#define ROOM   200          /* a track's in the test's images */
#define IMAGE  (12 + TRACKS * 12 + TRACKS * ROOM)

static int failures;
static int log_errors;

#define CHECK(x) do { if (!(x)) { failures++; \
   fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #x); } } while (0)

static void RETRO_CALLCONV log_line(enum retro_log_level level, const char *fmt, ...)
{
   (void)fmt;
   if (level == RETRO_LOG_ERROR)
      log_errors++;
}
retro_log_printf_t log_cb = log_line;

/* The three calls of libretro-common the module makes. */
bool path_mkdir(const char *dir) { return mkdir(dir, 0755) == 0; }
bool path_is_valid(const char *path) { struct stat st; return stat(path, &st) == 0; }
char *find_last_slash(const char *str) { return strrchr(str, '/'); }

static char tmpdir[300];

static const char *at(const char *name)
{
   static char buf[8][700];
   static int which;
   which = (which + 1) & 7;
   snprintf(buf[which], sizeof(buf[which]), "%s/%s", tmpdir, name);
   return buf[which];
}

static void put(const char *path, const void *data, size_t len)
{
   FILE *f = fopen(path, "wb");
   CHECK(f && fwrite(data, 1, len, f) == len);
   if (f)
      fclose(f);
}

static uint8_t *get(const char *path, size_t *len)
{
   FILE *f = fopen(path, "rb");
   uint8_t *p;

   *len = 0;
   if (!f)
      return NULL;
   fseek(f, 0, SEEK_END);
   *len = (size_t)ftell(f);
   fseek(f, 0, SEEK_SET);
   p = malloc(*len + 1);
   CHECK(fread(p, 1, *len, f) == *len);
   fclose(f);
   return p;
}

static bool is(const char *path, const void *data, size_t len)
{
   size_t got;
   uint8_t *p = get(path, &got);
   bool same  = p && got == len && !memcmp(p, data, len);
   free(p);
   return same;
}

static bool there(const char *path) { return path_is_valid(path); }

static void gz(const char *path, const void *data, size_t len)
{
   gzFile f = gzopen(path, "wb");
   CHECK(f && gzwrite(f, data, (unsigned)len) == (int)len);
   CHECK(f && gzclose(f) == Z_OK);
}

/* A disk of the player's, and the image a drive makes of its writes. */
static uint8_t disk[DISK];
static uint8_t image[IMAGE];

static void make_image(uint8_t mark)
{
   int i;
   memset(image, 0, sizeof(image));
   memcpy(image, "UAE-1ADF", 8);
   image[11] = TRACKS;
   for (i = 0; i < TRACKS; i++)
      image[12 + i * 12 + 7] = ROOM;
   memset(image + 12 + TRACKS * 12 + 90 * ROOM, mark, ROOM);
}

/* What is kept of a disk: by its bytes. */
static const char *kept_name(const char *saves, const uint8_t *data, size_t len, const char *twin)
{
   static char name[4][900];
   static int which;
   uint64_t hash = 0xcbf29ce484222325ULL;
   size_t i;
   which = (which + 1) & 3;
   for (i = 0; i < len; i++)
      hash = (hash ^ data[i]) * 0x100000001b3ULL;
   snprintf(name[which], sizeof(name[which]), "%s/%s/disks/%08lx%08lx-%lu%s.adf.gz", tmpdir, saves,
         (unsigned long)(hash >> 32), (unsigned long)(hash & 0xffffffffUL), (unsigned long)len, twin);
   return name[which];
}

static void session(const char *saves)
{
   char work[700];
   savedisk_reset();
   mkdir(at(saves), 0755);
   snprintf(work, sizeof(work), "%s/TEMP", at(saves));
   savedisk_set_directories(at(saves), work);
}

static void test_which_disks(void)
{
   CHECK(!savedisk_covers("/a/b.adf"));   /* no save directory yet */
   CHECK(savedisk_path("/a/b.adf") == NULL);
   session("which");
   CHECK(savedisk_covers("/rl/game/a.adf"));
   CHECK(savedisk_covers(at("which/TEMP/a.adf")));
   CHECK(savedisk_covers(at("whichever/a.adf")) && savedisk_covers(at("whicH/a.adf")));
   /* The core's own save disks are written themselves. */
   CHECK(!savedisk_covers(at("which/set.save0.adf")));
   CHECK(!savedisk_covers("") && !savedisk_covers(NULL) && !savedisk_covers("a.adf"));
   CHECK(savedisk_path(at("missing.adf")) == NULL);
   put(at("empty.adf"), disk, 0);
   CHECK(savedisk_path(at("empty.adf")) == NULL);
}

static void test_kept_and_brought_back(void)
{
   char work[700];
   size_t len, len_again;
   uint8_t *first, *again;

   session("one");
   put(at("game.adf"), disk, DISK);
   CHECK(savedisk_path(at("game.adf")) != NULL);
   strcpy(work, savedisk_path(at("game.adf")));
   savedisk_bring_back();
   CHECK(!there(work) && !savedisk_is_damaged(at("game.adf")));
   /* A disk nothing was written on leaves nothing. */
   CHECK(savedisk_store() && !there(kept_name("one", disk, DISK, "")));

   make_image(7);
   put(work, image, IMAGE);
   savedisk_written(at("game.adf"));
   CHECK(savedisk_store());
   first = get(kept_name("one", disk, DISK, ""), &len);
   CHECK(first && len < 4000);
   CHECK(is(at("game.adf"), disk, DISK));
   session("two");
   CHECK(!there(work));

   /* The next session has it on its first frame, under another name too. */
   put(at("renamed.adf"), disk, DISK);
   session("one");
   strcpy(work, savedisk_path(at("renamed.adf")));
   CHECK(!there(work));
   savedisk_bring_back();
   CHECK(is(work, image, IMAGE));
   /* The same tracks are the same file. */
   savedisk_written(at("renamed.adf"));
   CHECK(savedisk_store());
   again = get(kept_name("one", disk, DISK, ""), &len_again);
   CHECK(again && len == len_again && !memcmp(first, again, len));

   /* One met after the first frame has its own at once, and another disk
    * under a name met before is another disk. */
   session("one");
   savedisk_bring_back();
   strcpy(work, savedisk_path(at("game.adf")));
   CHECK(is(work, image, IMAGE));
   disk[5000] ^= 1;
   put(at("game.adf"), disk, DISK);
   CHECK(strcmp(work, savedisk_path(at("game.adf"))) != 0);
   CHECK(!there(work) && !there(savedisk_path(at("game.adf"))));
   disk[5000] ^= 1;
   put(at("game.adf"), disk, DISK);

   /* One a session that never closed left is not read. */
   session("three");
   strcpy(work, savedisk_path(at("game.adf")));
   session("three");
   put(work, image, IMAGE);
   CHECK(!strcmp(work, savedisk_path(at("game.adf"))) && !there(work));
   free(first);
   free(again);
}

static void check_damaged(const char *name, const void *data, size_t len)
{
   char work[700];

   put(name, data, len);
   session("bad");
   log_errors = 0;
   strcpy(work, savedisk_path(at("game.adf")));
   CHECK(!savedisk_is_damaged(at("game.adf")));
   savedisk_bring_back();
   CHECK(savedisk_is_damaged(at("game.adf")) && log_errors == 1);
   CHECK(!there(work));
   /* Whatever is written then leaves the file alone. */
   put(work, image, IMAGE);
   savedisk_written(at("game.adf"));
   CHECK(savedisk_store());
   savedisk_reset();
   CHECK(is(name, data, len));
}

static void test_damaged(void)
{
   char name[900];
   uint8_t *good, *bad;
   size_t len;

   session("bad");
   strcpy(name, kept_name("bad", disk, DISK, ""));
   mkdir(at("bad/disks"), 0755);
   make_image(9);
   gz(name, image, IMAGE);
   good = get(name, &len);
   CHECK(good != NULL);
   bad = malloc(len + IMAGE + 100);

   memcpy(bad, good, len);
   check_damaged(name, good, len - 1);          /* cut short */
   check_damaged(name, good, len / 2);
   check_damaged(name, good, 0);
   bad[len / 2] ^= 0x10;                         /* a byte of another kind */
   check_damaged(name, bad, len);
   check_damaged(name, "not a disk at all", 17);
   image[0] = 'X';                               /* another file, packed well */
   gz(name, image, IMAGE);
   free(good);
   good = get(name, &len);
   check_damaged(name, good, len);
   make_image(9);
   gz(name, image, IMAGE - 1);                   /* an image without its end */
   free(good);
   good = get(name, &len);
   check_damaged(name, good, len);
   image[11] = TRACKS + 1;                       /* more tracks than there are */
   gz(name, image, IMAGE);
   free(good);
   good = get(name, &len);
   check_damaged(name, good, len);
   image[11] = 0;
   gz(name, image, 12);
   free(good);
   good = get(name, &len);
   check_damaged(name, good, len);
   make_image(9);

   /* Whole again, it is read. */
   gz(name, image, IMAGE);
   session("bad");
   log_errors = 0;
   CHECK(savedisk_path(at("game.adf")) != NULL);
   savedisk_bring_back();
   CHECK(is(savedisk_path(at("game.adf")), image, IMAGE) && !log_errors);
   free(good);
   free(bad);
}

static void test_twins(void)
{
   static const uint8_t blank[4096];
   char a[700], b[700];

   session("twins");
   put(at("save a.adf"), blank, sizeof(blank));
   put(at("save b.adf"), blank, sizeof(blank));
   strcpy(a, savedisk_path(at("save a.adf")));
   strcpy(b, savedisk_path(at("save b.adf")));
   CHECK(strcmp(a, b) != 0 && !strcmp(a, savedisk_path(at("save a.adf"))));
   make_image(1);
   put(a, image, IMAGE);
   make_image(2);
   put(b, image, IMAGE);
   savedisk_written(at("save b.adf"));
   savedisk_written(at("save a.adf"));
   CHECK(savedisk_store());
   CHECK(there(kept_name("twins", blank, sizeof(blank), "")));
   CHECK(there(kept_name("twins", blank, sizeof(blank), "-2")));
   session("twins");
   savedisk_path(at("save a.adf"));
   savedisk_path(at("save b.adf"));
   savedisk_bring_back();
   CHECK(is(savedisk_path(at("save b.adf")), image, IMAGE));
   make_image(1);
   CHECK(is(savedisk_path(at("save a.adf")), image, IMAGE));
}

static int frames_until_due(void)
{
   int frames = 1;
   while (!savedisk_due() && frames < 10000)
      frames++;
   return frames;
}

static void test_when(void)
{
   int i;

   session("when");
   put(at("game.adf"), disk, DISK);
   for (i = 0; i < 1000; i++)
      CHECK(!savedisk_due());
   savedisk_written(at("a disk never met.adf"));
   savedisk_written(NULL);
   CHECK(!savedisk_due());
   put(savedisk_path(at("game.adf")), image, IMAGE);
   savedisk_written(at("game.adf"));
   CHECK(frames_until_due() == 50);
   CHECK(savedisk_store());
   for (i = 0; i < 1000; i++)
      CHECK(!savedisk_due());
   /* A game that never stops writing is kept too. */
   for (i = 1; i < 10000; i++)
   {
      savedisk_written(at("game.adf"));
      if (savedisk_due())
         break;
   }
   CHECK(i == 250);
   /* What cannot be kept says so, and is tried again. */
   remove(savedisk_path(at("game.adf")));
   CHECK(!savedisk_store());
   make_image(3);
   put(savedisk_path(at("game.adf")), image, IMAGE);
   CHECK(savedisk_store() && there(kept_name("when", disk, DISK, "")));
}

int main(int argc, char **argv)
{
   int i;

   snprintf(tmpdir, sizeof(tmpdir), "%s", argc > 1 ? argv[1] : ".");
   for (i = 0; i < DISK; i++)
      disk[i] = (uint8_t)(i * 7 + i / 512);
   test_which_disks();
   test_kept_and_brought_back();
   test_damaged();
   test_twins();
   test_when();
   savedisk_reset();
   if (failures)
   {
      fprintf(stderr, "savedisk_test: %d failure(s)\n", failures);
      return 1;
   }
   printf("savedisk_test: all checks passed\n");
   return 0;
}
