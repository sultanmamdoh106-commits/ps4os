# ps4os PS4 test payload (on-screen notification).
# Needs PS4_PAYLOAD_SDK pointing to ps4-payload-sdk (see ../README.md).

PS4_HOST ?= ps4
PS4_PORT ?= 9021
OUT ?= ../ps4os_hello.elf

ifdef PS4_PAYLOAD_SDK
    include $(PS4_PAYLOAD_SDK)/toolchain/orbis.mk
else
    $(error PS4_PAYLOAD_SDK is undefined)
endif

all: $(OUT)

$(OUT): main.c
	$(CC) -Wall -Werror -O2 -o $@ $^

clean:
	rm -f $(OUT)

# Send the payload to elfldr running on the console (port 9021) or to
# GoldHEN's BinLoader/payloader as described in ../README.md.
test: $(OUT)
	$(PS4_DEPLOY) -h $(PS4_HOST) -p $(PS4_PORT) $^
