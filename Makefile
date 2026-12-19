export DOTNET_SYSTEM_GLOBALIZATION_INVARIANT := 1
OO_PS4_TOOLCHAIN ?= /home/clauder/opt/OpenOrbis

ifeq ($(wildcard $(OO_PS4_TOOLCHAIN)/link.x),)
$(error OpenOrbis PS4 Toolchain not found at $(OO_PS4_TOOLCHAIN). Set OO_PS4_TOOLCHAIN=/path/to/OpenOrbis)
endif

TITLE        := PS4 Custom Backup
TITLE_ID     := CUSA99001
CONTENT_ID   := IV0000-$(TITLE_ID)_00-CUSTOMBACKUP0000
VERSION      := 01.32
PKG_NAME     := PS4BACKUP.pkg
PATCH_NAME   := PS4BACKUP_PATCH.pkg

CC           := clang
LD           := ld.lld
CREATE_FSELF := $(OO_PS4_TOOLCHAIN)/bin/linux/create-fself
PKG_TOOL     := $(OO_PS4_TOOLCHAIN)/bin/linux/PkgTool.Core

SRC_DIR      := src
INC_DIR      := include
BUILD_DIR    := build
ASSETS_DIR   := assets

C_SRCS       := $(wildcard $(SRC_DIR)/*.c)
OBJS         := $(patsubst %.c,$(BUILD_DIR)/%.o,$(notdir $(C_SRCS)))

JBC_DIR      := ps4-libjbc
OBJS         += $(BUILD_DIR)/jbc/jailbreak.o $(BUILD_DIR)/jbc/kernelrw.o

INCLUDES     := -I$(OO_PS4_TOOLCHAIN)/include -I$(INC_DIR) -I$(JBC_DIR)
CFLAGS       := --target=x86_64-pc-freebsd12-elf -DPS4_NATIVE_FS -fPIC -funwind-tables -O2 -Wall $(INCLUDES)
LDFLAGS      := -m elf_x86_64 -pie --script $(OO_PS4_TOOLCHAIN)/link.x \
                --eh-frame-hdr -L$(OO_PS4_TOOLCHAIN)/lib \
                $(OO_PS4_TOOLCHAIN)/lib/crt1.o
LIBS         := -lc -lkernel -lSceSystemService -lScePad -lSceVideoOut -lSceUserService -lSceKeyboard -lSceSysmodule -lSceNet -lSceSsl -lSceHttp -lSceAppInstUtil

all: $(PKG_NAME) $(PATCH_NAME)

$(BUILD_DIR)/%.o: $(SRC_DIR)/%.c $(wildcard include/*.h)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/eboot.elf: $(OBJS) Makefile
	$(LD) $(LDFLAGS) $(OBJS) $(LIBS) -o $@
	@if nm $@ | grep -Eq ' (lstat|fstatat)$$'; then echo "Unexpected lstat/fstatat dependency"; exit 1; fi

$(BUILD_DIR)/eboot.bin: $(BUILD_DIR)/eboot.elf
	$(CREATE_FSELF) -in=$< -eboot=$@ --paid 0x3800000000000011

$(BUILD_DIR)/param.sfo: Makefile
	@mkdir -p $(BUILD_DIR)
	$(PKG_TOOL) sfo_new $@
	$(PKG_TOOL) sfo_setentry $@ APP_TYPE --type Integer --maxsize 4 --value 1
	$(PKG_TOOL) sfo_setentry $@ APP_VER --type Utf8 --maxsize 8 --value "$(VERSION)"
	$(PKG_TOOL) sfo_setentry $@ ATTRIBUTE --type Integer --maxsize 4 --value 0
	$(PKG_TOOL) sfo_setentry $@ CATEGORY --type Utf8 --maxsize 4 --value "gd"
	$(PKG_TOOL) sfo_setentry $@ CONTENT_ID --type Utf8 --maxsize 48 --value "$(CONTENT_ID)"
	$(PKG_TOOL) sfo_setentry $@ DOWNLOAD_DATA_SIZE --type Integer --maxsize 4 --value 0
	$(PKG_TOOL) sfo_setentry $@ SYSTEM_VER --type Integer --maxsize 4 --value 0
	$(PKG_TOOL) sfo_setentry $@ TITLE --type Utf8 --maxsize 128 --value "$(TITLE)"
	$(PKG_TOOL) sfo_setentry $@ TITLE_ID --type Utf8 --maxsize 12 --value "$(TITLE_ID)"
	$(PKG_TOOL) sfo_setentry $@ VERSION --type Utf8 --maxsize 8 --value "$(VERSION)"

$(PKG_NAME): $(BUILD_DIR)/eboot.bin $(BUILD_DIR)/param.sfo
	@mkdir -p $(BUILD_DIR)/pkg/sce_sys $(ASSETS_DIR)
	@[ -f $(ASSETS_DIR)/dummy.bin ] || dd if=/dev/zero of=$(ASSETS_DIR)/dummy.bin bs=1M count=1 2>/dev/null
	cp $(BUILD_DIR)/eboot.bin $(BUILD_DIR)/pkg/
	cp $(ASSETS_DIR)/dummy.bin $(BUILD_DIR)/pkg/
	cp $(BUILD_DIR)/param.sfo $(BUILD_DIR)/pkg/sce_sys/
	cp $(ASSETS_DIR)/sce_sys/icon0.png $(BUILD_DIR)/pkg/sce_sys/
	cp $(ASSETS_DIR)/ca-bundle.pem $(BUILD_DIR)/pkg/
	@mkdir -p $(BUILD_DIR)/pkg/sce_module $(BUILD_DIR)/pkg/sce_sys/about
	cp $(OO_PS4_TOOLCHAIN)/samples/hello_world/sce_module/libc.prx $(OO_PS4_TOOLCHAIN)/samples/hello_world/sce_module/libSceFios2.prx $(BUILD_DIR)/pkg/sce_module/
	cp $(OO_PS4_TOOLCHAIN)/samples/hello_world/sce_sys/about/right.sprx $(BUILD_DIR)/pkg/sce_sys/about/
	cd $(BUILD_DIR)/pkg && "$(abspath $(OO_PS4_TOOLCHAIN))/bin/linux/create-gp4" -out project.gp4 --content-id="$(CONTENT_ID)" --files "eboot.bin dummy.bin ca-bundle.pem sce_sys/param.sfo sce_sys/icon0.png sce_sys/about/right.sprx sce_module/libc.prx sce_module/libSceFios2.prx"
	$(PKG_TOOL) pkg_build $(BUILD_DIR)/pkg/project.gp4 .
	mv -f $(CONTENT_ID).pkg $(PKG_NAME)
	$(PKG_TOOL) pkg_validate --verbose $(PKG_NAME)

$(PATCH_NAME): $(PKG_NAME)
	rm -rf $(BUILD_DIR)/patch-pkg $(BUILD_DIR)/patch-output
	cp -a $(BUILD_DIR)/pkg $(BUILD_DIR)/patch-pkg
	$(PKG_TOOL) sfo_setentry $(BUILD_DIR)/patch-pkg/sce_sys/param.sfo CATEGORY --type Utf8 --maxsize 4 --value gp
	sed -i 's|<volume_type>pkg_ps4_app</volume_type>|<volume_type>pkg_ps4_patch</volume_type>|' $(BUILD_DIR)/patch-pkg/project.gp4
	grep -q '<volume_type>pkg_ps4_patch</volume_type>' $(BUILD_DIR)/patch-pkg/project.gp4
	@mkdir -p $(BUILD_DIR)/patch-output
	$(PKG_TOOL) pkg_build $(BUILD_DIR)/patch-pkg/project.gp4 $(BUILD_DIR)/patch-output
	mv -f $(BUILD_DIR)/patch-output/$(CONTENT_ID).pkg $(PATCH_NAME)
	$(PKG_TOOL) pkg_validate --verbose $(PATCH_NAME)

clean:
	rm -rf $(BUILD_DIR) $(PKG_NAME) $(PATCH_NAME) $(CONTENT_ID).pkg

.PHONY: all clean

$(BUILD_DIR)/jbc/%.o: $(JBC_DIR)/%.c $(wildcard $(JBC_DIR)/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -mno-red-zone -ffreestanding -c $< -o $@

$(BUILD_DIR)/system_access.o: $(wildcard $(JBC_DIR)/*.h)
