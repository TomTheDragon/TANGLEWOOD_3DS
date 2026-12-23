# Nintendo 3DS build. Needs devkitPro's 3ds-dev group; run "make" for build/tanglewood.3dsx
ifeq ($(strip $(DEVKITARM)),)
$(error DEVKITARM is not set: install devkitPro 3ds-dev first, see README.md)
endif
DEVKITPRO ?= /opt/devkitpro
CC := $(DEVKITARM)/bin/arm-none-eabi-gcc
TOOLS := $(DEVKITPRO)/tools/bin
SRC := ../TANGLEWOOD/bigevilframework
ifeq ($(wildcard $(SRC)/TANGLEWD/MAIN.ASM),)
$(error The original source is missing. Get it with: git submodule update --init)
endif
GEN := build/gen
OBJ := build/ctr
ARCH := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
CFLAGS := $(ARCH) -O2 -std=gnu11 -mword-relocations -ffunction-sections -fno-strict-aliasing -Wall -Wno-unused \
 -Wno-misleading-indentation -D__3DS__ -Iruntime -I$(GEN) -I$(DEVKITPRO)/libctru/include
GAME := $(foreach n,00 01 02 03 04 05 06 07 08 09 10 11 12 13 14 15,game_$(n))
OBJS := $(GAME:%=$(OBJ)/%.o) $(OBJ)/hooks.o $(OBJ)/vdp.o $(OBJ)/sound.o $(OBJ)/save.o $(OBJ)/panel.o $(OBJ)/main.o $(OBJ)/gfx_shbin.o $(OBJ)/rom.o
OUT := build/tanglewood
$(OUT).3dsx: $(OUT).elf $(OUT).smdh ; $(TOOLS)/3dsxtool $< $@ --smdh=$(OUT).smdh
$(OBJ)/icon.png: build/game.pkl tools/icon.py ; @mkdir -p $(OBJ); python3 tools/icon.py build/game.pkl $@ idle_frame_0 13 6 24
$(OUT).smdh: $(OBJ)/icon.png ; $(TOOLS)/smdhtool --create "TANGLEWOOD" "Unofficial 3DS port (GPLv3)" "Big Evil Corporation" $(OBJ)/icon.png $@
$(OUT).elf: $(OBJS) ; $(CC) -specs=3dsx.specs $(ARCH) -Wl,--gc-sections $^ -L$(DEVKITPRO)/libctru/lib -lcitro3d -lctru -lm -o $@
$(OBJ)/game_%.o: $(GEN)/stamp runtime/tw68k.h ; @mkdir -p $(OBJ); $(CC) $(CFLAGS) -c $(GEN)/game_$*.c -o $@
$(OBJ)/%.o: runtime/%.c runtime/tw68k.h $(GEN)/stamp ; @mkdir -p $(OBJ); $(CC) $(CFLAGS) -c $< -o $@
$(OBJ)/vdp.o $(OBJ)/sound.o: CFLAGS += -O3
$(OBJ)/gfx.shbin: ctr/gfx.v.pica ; @mkdir -p $(OBJ); $(TOOLS)/picasso -o $@ $<
$(OBJ)/gfx_shbin.s: $(OBJ)/gfx.shbin ; cd $(OBJ) && $(TOOLS)/bin2s -H gfx_shbin.h gfx.shbin > gfx_shbin.s
$(OBJ)/gfx_shbin.o: $(OBJ)/gfx_shbin.s ; $(CC) $(ARCH) -c $< -o $@
$(OBJ)/main.o: CFLAGS += -I$(OBJ)
$(OBJ)/main.o: ctr/main.c runtime/tw68k.h $(OBJ)/gfx_shbin.s ; @mkdir -p $(OBJ); $(CC) $(CFLAGS) -c $< -o $@
$(OBJ)/rom.o: runtime/rom.S $(GEN)/stamp ; @mkdir -p $(OBJ); $(CC) $(ARCH) -c -Wa,-I$(GEN) $< -o $@
$(GEN)/stamp: build/game.pkl tools/gen_c.py tools/symbols.txt tools/extend.py tools/extend.txt ; python3 tools/gen_c.py build/game.pkl $(GEN) tools/symbols.txt && python3 tools/extend.py build/game.pkl tools/extend.txt $(GEN)/extend.h && touch $@
build/game.pkl: tools/asm68.py tools/wide.txt tools/patches.txt ; @mkdir -p build; python3 tools/asm68.py $(SRC) $@ FINAL=1 @tools/wide.txt @tools/patches.txt
