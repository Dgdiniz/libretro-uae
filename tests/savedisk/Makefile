# Tests for libretro/savedisk.c, what a game writes on its floppies.
# Run by hand:
#   make check
#   make check SANITIZER=address,undefined

CORE   := ../..
LIBZ   := $(CORE)/deps/libz
CC     ?= cc
TARGET := savedisk_test

CFLAGS ?= -O1 -g
CFLAGS += -Wall -Wextra -Wdeclaration-after-statement -DHAVE_UNISTD_H \
          -I$(CORE) -I$(CORE)/libretro -I$(CORE)/libretro-common/include -I$(LIBZ)
ifneq ($(SANITIZER),)
CFLAGS  += -fsanitize=$(SANITIZER) -fno-omit-frame-pointer
LDFLAGS += -fsanitize=$(SANITIZER)
endif

ZLIB := adler32 crc32 deflate gzclose gzlib gzread gzwrite inffast inflate inftrees trees zutil

check: $(TARGET)
	rm -rf savedisk_test_tmp && mkdir savedisk_test_tmp
	./$(TARGET) savedisk_test_tmp
	rm -rf savedisk_test_tmp

$(TARGET): savedisk_test.c $(CORE)/libretro/savedisk.c $(CORE)/libretro/savedisk.h
	for f in $(ZLIB); do $(CC) -O1 -w -DHAVE_UNISTD_H -I$(LIBZ) -c $(LIBZ)/$$f.c -o z_$$f.o || exit 1; done
	$(CC) $(CFLAGS) savedisk_test.c $(CORE)/libretro/savedisk.c z_*.o -o $@ $(LDFLAGS)
	rm -f z_*.o

clean:
	rm -rf $(TARGET) savedisk_test_tmp z_*.o

.PHONY: check clean
