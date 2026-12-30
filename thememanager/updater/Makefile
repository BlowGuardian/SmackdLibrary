# thememanager/updater/Makefile
# Build the SmackdThemes self-updater payload (PS4 ELF for GoldHEN PayLoader port 9090).
ifdef PS4_PAYLOAD_SDK
    include $(PS4_PAYLOAD_SDK)/toolchain/orbis.mk
else
    $(error PS4_PAYLOAD_SDK is undefined)
endif

PAYLOAD := updater.elf
SRCS    := updater.c
CFLAGS  := -Wall -Wextra -O2

all: $(PAYLOAD)

%.elf: $(SRCS)
	$(CC) $(CFLAGS) $^ -o $@

clean:
	-rm -f *.o *.elf
