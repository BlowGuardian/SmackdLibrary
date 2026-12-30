# Makefile
# GNU Make / OpenOrbis PS4 C++17 & Host test build / Linux host / PS4 target
TITLE       := SmackdLibrary
VERSION     := 01.00
TITLE_ID    := SMKD00001
CONTENT_ID  := IV0000-SMKD00001_00-SMACKDLIBRARY000
PKG_NAME    := $(TITLE)_v$(VERSION).pkg
GIT_COMMIT  := $(shell git rev-parse --short HEAD 2>/dev/null || echo dev)

TOOLCHAIN   := $(OO_PS4_TOOLCHAIN)
PKG_BIN     := $(TOOLCHAIN)/bin/linux

INTDIR      := build/ps4
HOST_DIR    := build/host
ELF         := $(INTDIR)/smackd.elf
OELF        := $(INTDIR)/smackd.oelf

CC          := clang
CXX         := clang++
LD          := ld.lld

PS4_CPPS    := $(filter-out src/platform_host.cpp,$(wildcard src/*.cpp src/ui/*.cpp))
PS4_OBJS    := $(patsubst src/%.cpp,$(INTDIR)/%.o,$(PS4_CPPS)) $(INTDIR)/cJSON.o

COMMON_INC  := -Isrc -Ithird_party/cjson -Ithird_party/stb -Ithird_party/jsmn -DSMKD_BUILD_COMMIT=\"$(GIT_COMMIT)\"
PS4_FLAGS   := --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -O2 -Wall -Wextra \
               -D__ORBIS__ -D__PS4__ -D_POSIX_C_SOURCE=200809L \
               -isysroot $(TOOLCHAIN) -isystem $(TOOLCHAIN)/include $(COMMON_INC)
PS4_CXXFLAGS:= $(PS4_FLAGS) -std=c++17 -isystem $(TOOLCHAIN)/include/c++/v1

WRAPS       := --wrap=malloc --wrap=free --wrap=calloc --wrap=realloc --wrap=posix_memalign --wrap=memalign \
               --wrap=fopen --wrap=fdopen --wrap=fclose --wrap=fflush --wrap=__cxa_atexit
LIBS        := -ljbc -lcurl -lmbedtls -lmbedx509 -lmbedcrypto -lz \
               -lSceVideoOut -lSceSysmodule -lSceFreeType -lScePad -lSceUserService \
               -lSceLncUtil -lSceSystemService -lSceNet -lSceNetCtl -lSceCommonDialog -lSceImeDialog \
               -lc -lkernel -lc++ -lSceLibcInternal
LDFLAGS     := $(WRAPS) -m elf_x86_64 -pie --script $(TOOLCHAIN)/link.x --eh-frame-hdr \
               -L$(TOOLCHAIN)/lib $(LIBS) $(TOOLCHAIN)/lib/crt1.o

ASSETS      := $(shell find assets -type f 2>/dev/null | LC_ALL=C sort)
LIBMODULES  := $(wildcard sce_module/*.prx)
RIGHT_SPRX  := $(wildcard sce_sys/about/right.sprx)

HOST_CXX    := g++
HOST_CC     := gcc
HOST_FLAGS  := -std=c++17 -O2 -Wall -Wextra -pthread $(COMMON_INC) $$(pkg-config --cflags freetype2)
HOST_LIBS   := $$(pkg-config --libs freetype2) -lm -pthread
HOST_CPPS   := $(filter-out src/main.cpp src/platform_ps4.cpp src/libc_locks.cpp,$(wildcard src/*.cpp src/ui/*.cpp))

all: $(PKG_NAME)

$(INTDIR) $(INTDIR)/ui $(HOST_DIR):
	mkdir -p $@

$(INTDIR)/%.o: src/%.cpp | $(INTDIR) $(INTDIR)/ui
	@mkdir -p $(dir $@)
	$(CXX) $(PS4_CXXFLAGS) -c $< -o $@

$(INTDIR)/cJSON.o: third_party/cjson/cJSON.c | $(INTDIR)
	$(CC) $(PS4_FLAGS) -c $< -o $@

eboot.bin: $(PS4_OBJS)
	$(LD) $(PS4_OBJS) -o $(ELF) $(LDFLAGS)
	$(PKG_BIN)/create-fself -in=$(ELF) -out=$(OELF) --eboot "$@" --paid 0x3800000000000011

sce_sys/param.sfo: Makefile
	$(PKG_BIN)/PkgTool.Core sfo_new $@
	$(PKG_BIN)/PkgTool.Core sfo_setentry $@ APP_TYPE --type Integer --maxsize 4 --value 1
	$(PKG_BIN)/PkgTool.Core sfo_setentry $@ APP_VER --type Utf8 --maxsize 8 --value '$(VERSION)'
	$(PKG_BIN)/PkgTool.Core sfo_setentry $@ ATTRIBUTE --type Integer --maxsize 4 --value 0
	$(PKG_BIN)/PkgTool.Core sfo_setentry $@ CATEGORY --type Utf8 --maxsize 4 --value 'gd'
	$(PKG_BIN)/PkgTool.Core sfo_setentry $@ CONTENT_ID --type Utf8 --maxsize 48 --value '$(CONTENT_ID)'
	$(PKG_BIN)/PkgTool.Core sfo_setentry $@ DOWNLOAD_DATA_SIZE --type Integer --maxsize 4 --value 0
	$(PKG_BIN)/PkgTool.Core sfo_setentry $@ SYSTEM_VER --type Integer --maxsize 4 --value 0
	$(PKG_BIN)/PkgTool.Core sfo_setentry $@ TITLE --type Utf8 --maxsize 128 --value '$(TITLE)'
	$(PKG_BIN)/PkgTool.Core sfo_setentry $@ TITLE_ID --type Utf8 --maxsize 12 --value '$(TITLE_ID)'
	$(PKG_BIN)/PkgTool.Core sfo_setentry $@ VERSION --type Utf8 --maxsize 8 --value '$(VERSION)'

pkg.gp4: eboot.bin sce_sys/param.sfo sce_sys/icon0.png sce_sys/pic1.png $(RIGHT_SPRX) $(LIBMODULES) $(ASSETS)
	python3 tools/make_gp4.py --out $@ --content-id $(CONTENT_ID) $^

$(PKG_NAME): pkg.gp4
	$(PKG_BIN)/PkgTool.Core pkg_build $< .
	mv -f "$(CONTENT_ID).pkg" "$(PKG_NAME)"

host-test: | $(HOST_DIR)
	$(HOST_CC) -O2 -Wall -Wextra -Ithird_party/cjson -c third_party/cjson/cJSON.c -o $(HOST_DIR)/cJSON.o
	$(HOST_CXX) $(HOST_FLAGS) $(HOST_CPPS) tests/smoke_test.cpp $(HOST_DIR)/cJSON.o -o $(HOST_DIR)/smoke_test $(HOST_LIBS)
	$(HOST_CXX) $(HOST_FLAGS) $(HOST_CPPS) tests/ui_test.cpp $(HOST_DIR)/cJSON.o -o $(HOST_DIR)/ui_test $(HOST_LIBS)
	$(HOST_CXX) $(HOST_FLAGS) $(HOST_CPPS) tests/catalog_test.cpp $(HOST_DIR)/cJSON.o -o $(HOST_DIR)/catalog_test $(HOST_LIBS)
	$(HOST_CXX) $(HOST_FLAGS) $(HOST_CPPS) tests/download_test.cpp $(HOST_DIR)/cJSON.o -o $(HOST_DIR)/download_test $(HOST_LIBS)
	$(HOST_CXX) $(HOST_FLAGS) $(HOST_CPPS) tests/m5_test.cpp $(HOST_DIR)/cJSON.o -o $(HOST_DIR)/m5_test $(HOST_LIBS)
	$(HOST_CXX) $(HOST_FLAGS) -Imodloader -Isrc modloader/logic.cpp modloader/sync.cpp src/system.cpp src/log.cpp src/sha256.cpp tests/modloader_test.cpp $(HOST_DIR)/cJSON.o -o $(HOST_DIR)/modloader_test $(HOST_LIBS) -lz
	$(HOST_CXX) $(HOST_FLAGS) -Ithememanager -Isrc thememanager/theme_config.cpp thememanager/update.cpp src/system.cpp src/log.cpp src/sha256.cpp tests/thememanager_test.cpp -o $(HOST_DIR)/thememanager_test $(HOST_LIBS)
	./$(HOST_DIR)/smoke_test
	./$(HOST_DIR)/ui_test
	./$(HOST_DIR)/catalog_test
	./$(HOST_DIR)/download_test
	./$(HOST_DIR)/m5_test
	./$(HOST_DIR)/modloader_test
	./$(HOST_DIR)/thememanager_test

clean:
	rm -rf build eboot.bin pkg.gp4 sce_sys/param.sfo *.pkg dist

.PHONY: all host-test clean
