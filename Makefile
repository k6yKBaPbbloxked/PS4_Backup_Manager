OO_PS4_TOOLCHAIN ?= /opt/OpenOrbis

ifeq ($(wildcard $(OO_PS4_TOOLCHAIN)/link.x),)
$(error OpenOrbis PS4 Toolchain link.x not found at $(OO_PS4_TOOLCHAIN). Set OO_PS4_TOOLCHAIN to the toolchain root directory.)
endif

TITLE        := PS4 Custom Backup
TITLE_ID     := CUSA99001
CONTENT_ID   := IV0000-$(TITLE_ID)_00-CUSTOMBACKUP0000
VERSION      := 01.00
PKG_NAME     := PS4_Custom_Backup.pkg

CC           := clang
LD           := ld.lld
CREATE_FSELF := $(OO_PS4_TOOLCHAIN)/bin/linux/create-fself
PKG_TOOL     := $(OO_PS4_TOOLCHAIN)/bin/linux/PkgTool.Core

SRC_DIR      := src
INC_DIR      := include
JBC_DIR      := ps4-libjbc
BUILD_DIR    := build
ASSETS_DIR   := assets

C_SRCS       := $(wildcard $(SRC_DIR)/*.c) $(wildcard $(JBC_DIR)/*.c)
OBJS         := $(patsubst %.c,$(BUILD_DIR)/%.o,$(notdir $(C_SRCS)))

INCLUDES     := -I$(OO_PS4_TOOLCHAIN)/include -I$(INC_DIR) -I$(JBC_DIR)
CFLAGS       := --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -O2 -Wall $(INCLUDES)

LDFLAGS      := -m elf_x86_64 -pie --script $(OO_PS4_TOOLCHAIN)/link.x \
                --eh-frame-hdr -L$(OO_PS4_TOOLCHAIN)/lib \
                $(OO_PS4_TOOLCHAIN)/lib/crt1.o

LIBS         := -lc -lkernel -lSceSystemService -lScePad -lSceVideoOut -lSceUserService

all: $(PKG_NAME)

$(BUILD_DIR)/%.o: $(SRC_DIR)/%.c
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: $(JBC_DIR)/%.c
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/eboot.elf: $(OBJS)
	$(LD) $(LDFLAGS) $(OBJS) $(LIBS) -o $@

$(BUILD_DIR)/eboot.bin: $(BUILD_DIR)/eboot.elf
	$(CREATE_FSELF) -in=$< --out=$@ --paid 0x3800000000000011

$(BUILD_DIR)/param.sfo:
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
	@mkdir -p $(BUILD_DIR)/pkg/sce_sys
	cp $(BUILD_DIR)/eboot.bin $(BUILD_DIR)/pkg/
	cp $(BUILD_DIR)/param.sfo $(BUILD_DIR)/pkg/sce_sys/
	cp $(ASSETS_DIR)/sce_sys/icon0.png $(BUILD_DIR)/pkg/sce_sys/
	$(PKG_TOOL) gp4_proj_create --volume_type pkg_ps4_app --content_id $(CONTENT_ID) \
		--passcode 00000000000000000000000000000000 --entitlement_key 00000000000000000000000000000000 \
		$(BUILD_DIR)/pkg $(BUILD_DIR)/project.gp4
	$(PKG_TOOL) pkg_build $(BUILD_DIR)/project.gp4 .

clean:
	rm -rf $(BUILD_DIR) $(PKG_NAME)

.PHONY: all clean
