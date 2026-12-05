OO_PS4_TOOLCHAIN ?= /opt/OpenOrbis
BIN_DIR      := $(OO_PS4_TOOLCHAIN)/bin/linux
CC           := clang
LD           := ld.lld
CREATE_FSELF := $(BIN_DIR)/create-fself
CREATE_GP4   := $(BIN_DIR)/create-gp4
PKG_TOOL     := $(BIN_DIR)/PkgTool.Core

TITLE        := PS4 Custom Backup
TITLE_ID     := CUSA99001
CONTENT_ID   := IV0000-$(TITLE_ID)_00-CUSTOMBACKUP0000
VERSION      := 01.00
PKG_NAME     := PS4_Custom_Backup.pkg

SRC_DIR      := src
JBC_DIR      := ps4-libjbc
INC_DIR      := include
BUILD_DIR    := build
STAGE_DIR    := $(BUILD_DIR)/pkg

C_SRCS       := $(wildcard $(SRC_DIR)/*.c) $(wildcard $(JBC_DIR)/*.c)
OBJS         := $(patsubst %.c,$(BUILD_DIR)/%.o,$(C_SRCS))

INCLUDES     := -I$(OO_PS4_TOOLCHAIN)/include -I$(INC_DIR) -I$(JBC_DIR)
CFLAGS       := --target=x86_64-pc-freebsd12-elf -isysroot $(OO_PS4_TOOLCHAIN) \
                -fPIC -funwind-tables -O2 -Wall $(INCLUDES)
LDFLAGS      := -m elf_x86_64 -pie --script $(OO_PS4_TOOLCHAIN)/link.x \
                --eh-frame-hdr -L$(OO_PS4_TOOLCHAIN)/lib \
                $(OO_PS4_TOOLCHAIN)/lib/crt1.o
LIBS         := -lc -lkernel -lSceSystemService -lScePad -lSceVideoOut -lSceUserService

.NOTPARALLEL:
.PHONY: all clean check-tools
all: check-tools $(PKG_NAME)

check-tools:
	@test -f "$(OO_PS4_TOOLCHAIN)/link.x" || (echo "Missing OpenOrbis link.x under $(OO_PS4_TOOLCHAIN)" >&2; exit 1)
	@test -x "$(CREATE_FSELF)" || (echo "Missing executable: $(CREATE_FSELF)" >&2; exit 1)
	@test -x "$(CREATE_GP4)" || (echo "Missing executable: $(CREATE_GP4)" >&2; exit 1)
	@test -x "$(PKG_TOOL)" || (echo "Missing executable: $(PKG_TOOL)" >&2; exit 1)

$(BUILD_DIR)/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c "$<" -o "$@"

$(BUILD_DIR)/eboot.elf: $(OBJS)
	$(LD) $(OBJS) $(LDFLAGS) $(LIBS) -o "$@"

$(BUILD_DIR)/eboot.bin: $(BUILD_DIR)/eboot.elf
	"$(CREATE_FSELF)" -in="$<" --out="$(BUILD_DIR)/eboot.oelf" --eboot="$@" --paid 0x3800000000000011

$(BUILD_DIR)/param.sfo:
	@mkdir -p "$(@D)"
	"$(PKG_TOOL)" sfo_new "$@"
	"$(PKG_TOOL)" sfo_setentry "$@" APP_TYPE --type Integer --maxsize 4 --value 1
	"$(PKG_TOOL)" sfo_setentry "$@" APP_VER --type Utf8 --maxsize 8 --value "$(VERSION)"
	"$(PKG_TOOL)" sfo_setentry "$@" ATTRIBUTE --type Integer --maxsize 4 --value 0
	"$(PKG_TOOL)" sfo_setentry "$@" CATEGORY --type Utf8 --maxsize 4 --value gd
	"$(PKG_TOOL)" sfo_setentry "$@" CONTENT_ID --type Utf8 --maxsize 48 --value "$(CONTENT_ID)"
	"$(PKG_TOOL)" sfo_setentry "$@" DOWNLOAD_DATA_SIZE --type Integer --maxsize 4 --value 0
	"$(PKG_TOOL)" sfo_setentry "$@" SYSTEM_VER --type Integer --maxsize 4 --value 0
	"$(PKG_TOOL)" sfo_setentry "$@" TITLE --type Utf8 --maxsize 128 --value "$(TITLE)"
	"$(PKG_TOOL)" sfo_setentry "$@" TITLE_ID --type Utf8 --maxsize 12 --value "$(TITLE_ID)"
	"$(PKG_TOOL)" sfo_setentry "$@" VERSION --type Utf8 --maxsize 8 --value "$(VERSION)"

$(PKG_NAME): $(BUILD_DIR)/eboot.bin $(BUILD_DIR)/param.sfo
	@mkdir -p "$(STAGE_DIR)/sce_sys"
	cp "$(BUILD_DIR)/eboot.bin" "$(STAGE_DIR)/eboot.bin"
	cp "$(BUILD_DIR)/param.sfo" "$(STAGE_DIR)/sce_sys/param.sfo"
	cp "assets/sce_sys/icon0.png" "$(STAGE_DIR)/sce_sys/icon0.png"
	cd "$(STAGE_DIR)" && "$(CREATE_GP4)" -out "$(abspath $(BUILD_DIR)/project.gp4)" \
		--content-id="$(CONTENT_ID)" --files "eboot.bin sce_sys/param.sfo sce_sys/icon0.png"
	"$(PKG_TOOL)" pkg_build "$(BUILD_DIR)/project.gp4" .
	@test -s "$(CONTENT_ID).pkg" || (echo "PkgTool did not create $(CONTENT_ID).pkg" >&2; exit 1)
	mv "$(CONTENT_ID).pkg" "$(PKG_NAME)"
	@test -s "$(PKG_NAME)"

clean:
	rm -rf "$(BUILD_DIR)" "$(PKG_NAME)" "$(CONTENT_ID).pkg"
