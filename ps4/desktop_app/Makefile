# ps4os desktop test app (foreground fake PKG).
# Needs OO_PS4_TOOLCHAIN pointing to the OpenOrbis PS4 toolchain (see README.md).

TITLE      := ps4os desktop test
VERSION    := 1.00
# TITLE_ID must be 4 uppercase letters then 5 digits (a digit in the letters
# part makes the installer fail with SCE_BGFT_ERROR_INVALID_CONTENTID).
TITLE_ID   := PSOD00001
CONTENT_ID := IV0000-PSOD00001_00-PSODDESKTOP00000

TOOLCHAIN  := $(OO_PS4_TOOLCHAIN)
LIBS       := -lc -lkernel -lSceVideoOut -lSceSystemService -lScePad -lSceUserService -lSceRtc

CC         := clang
LD         := ld.lld

CFLAGS     := --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -c \
              -isysroot $(TOOLCHAIN) -isystem $(TOOLCHAIN)/include
LDFLAGS    := -m elf_x86_64 -pie --script $(TOOLCHAIN)/link.x --eh-frame-hdr \
              -L$(TOOLCHAIN)/lib $(LIBS) $(TOOLCHAIN)/lib/crt1.o

PKGTOOL    := $(TOOLCHAIN)/bin/linux/PkgTool.Core
CREATE_GP4 := $(TOOLCHAIN)/bin/linux/create-gp4
CREATE_SELF:= $(TOOLCHAIN)/bin/linux/create-fself

STAGE      := stage
PACKAGE    := $(CONTENT_ID).pkg

.PHONY: all clean check-env

all: $(PACKAGE)

check-env:
	@test -n "$(OO_PS4_TOOLCHAIN)" || (echo "OO_PS4_TOOLCHAIN is not set"; exit 1)

main.o: main.c font.h check-env
	$(CC) $(CFLAGS) -o $@ main.c

desktop_app.elf: main.o
	$(LD) main.o -o $@ $(LDFLAGS)

$(STAGE)/eboot.bin: desktop_app.elf check-env
	mkdir -p $(STAGE)/sce_sys/about $(STAGE)/sce_module
	$(CREATE_SELF) -in=desktop_app.elf -out=desktop_app.oelf --eboot "$@" --paid 0x3800000000000011
	cp sce_sys/icon0.png $(STAGE)/sce_sys/icon0.png
	cp $(TOOLCHAIN)/samples/piglet/sce_sys/about/right.sprx $(STAGE)/sce_sys/about/right.sprx
	cp $(TOOLCHAIN)/samples/piglet/sce_module/libc.prx $(STAGE)/sce_module/libc.prx
	cp $(TOOLCHAIN)/samples/piglet/sce_module/libSceFios2.prx $(STAGE)/sce_module/libSceFios2.prx

$(STAGE)/sce_sys/param.sfo: $(STAGE)/eboot.bin check-env
	rm -f $@
	DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1 $(PKGTOOL) sfo_new $@
	DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1 $(PKGTOOL) sfo_setentry $@ APP_TYPE --type Integer --maxsize 4 --value 1
	DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1 $(PKGTOOL) sfo_setentry $@ APP_VER --type Utf8 --maxsize 8 --value '$(VERSION)'
	DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1 $(PKGTOOL) sfo_setentry $@ ATTRIBUTE --type Integer --maxsize 4 --value 0
	DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1 $(PKGTOOL) sfo_setentry $@ CATEGORY --type Utf8 --maxsize 4 --value 'gd'
	DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1 $(PKGTOOL) sfo_setentry $@ CONTENT_ID --type Utf8 --maxsize 48 --value '$(CONTENT_ID)'
	DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1 $(PKGTOOL) sfo_setentry $@ DOWNLOAD_DATA_SIZE --type Integer --maxsize 4 --value 0
	DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1 $(PKGTOOL) sfo_setentry $@ SYSTEM_VER --type Integer --maxsize 4 --value 0
	DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1 $(PKGTOOL) sfo_setentry $@ TITLE --type Utf8 --maxsize 128 --value '$(TITLE)'
	DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1 $(PKGTOOL) sfo_setentry $@ TITLE_ID --type Utf8 --maxsize 12 --value '$(TITLE_ID)'
	DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1 $(PKGTOOL) sfo_setentry $@ VERSION --type Utf8 --maxsize 8 --value '$(VERSION)'

$(STAGE)/pkg.gp4: $(STAGE)/sce_sys/param.sfo check-env
	cd $(STAGE) && $(CREATE_GP4) -out pkg.gp4 --content-id=$(CONTENT_ID) --files "eboot.bin sce_sys/about/right.sprx sce_sys/param.sfo sce_sys/icon0.png sce_module/libc.prx sce_module/libSceFios2.prx"

$(PACKAGE): $(STAGE)/pkg.gp4
	cd $(STAGE) && DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1 $(PKGTOOL) pkg_build pkg.gp4 ../
	rm -f $(STAGE)/pkg.gp4

clean:
	rm -rf $(STAGE) $(PACKAGE) main.o desktop_app.elf desktop_app.oelf
