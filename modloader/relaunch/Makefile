# modloader/relaunch/Makefile
# Build the #GetSmackd Mods relaunch helper payload (PS4 ELF, sent to GoldHEN PayLoader).
# Usage: make -C modloader/relaunch PS4_PAYLOAD_SDK=/path/to/ps4-payload-sdk
ifdef PS4_PAYLOAD_SDK
    include $(PS4_PAYLOAD_SDK)/toolchain/orbis.mk
else
    $(error PS4_PAYLOAD_SDK is undefined)
endif

PAYLOAD := relaunch.elf
SRCS    := relaunch.c
CFLAGS  := -Wall -Wextra -O2

all: $(PAYLOAD)

%.elf: $(SRCS)
	$(CC) $(CFLAGS) $^ -o $@

clean:
	-rm -f *.o *.elf
