PS4_HOST ?= ps4
PS4_PORT ?= 9021
OUT ?= ../ps4os_desktop.elf

ifdef PS4_PAYLOAD_SDK
    include $(PS4_PAYLOAD_SDK)/toolchain/orbis.mk
else
    $(error PS4_PAYLOAD_SDK is undefined)
endif

all: $(OUT)

$(OUT): main.c font.h
	$(CC) -Wall -Werror -O2 -o $@ main.c -ldl

clean:
	rm -f $(OUT)

test: $(OUT)
	$(PS4_DEPLOY) -h $(PS4_HOST) -p $(PS4_PORT) $^
