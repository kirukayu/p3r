#---------------------------------------------------------------------------------
# Ounce2NX — devkitA64 + libnx build of the game front end:
#   FRONT=game      o2n-game.nso + .npdm: the runtime that every game's installed
#                   title runs (scripts/pack-game.py packs it per game)
# The settings app (Ounce2NX.nro) is a CMake build: scripts/build-settings.sh.
#---------------------------------------------------------------------------------
.SUFFIXES:

ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=<path to>/devkitpro")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITPRO)/libnx/switch_rules

FRONT       ?= game
INCLUDES    := ../include
# P3R fork: prebuilt DKSH modules embedded as they are (gpu_taau: the port's passes, built with the P3R uam fork).
DATA        := ../src/runtime/shaders_bin
APP_AUTHOR  := Ounce2NX contributors
APP_VERSION := 0.1.4.1
NO_ICON     := 1

ifeq ($(FRONT),game)
TARGET      := o2n-game
BUILD       := build/game
SOURCES     := ../src/game ../src/runtime ../src/common
# Template; scripts/pack-game.py writes each game's npdm with its title ID.
CONFIG_JSON := ../config/game.npdm.json
APP_TITLE   := Ounce2NX game runtime
# Lazy memory's exception entry runs before libnx's (src/runtime/commit_asm.s).
# The GPU command submission ioctl is wrapped to keep the driver's result of
# a refused submission (src/runtime/nvn_dk.c), which deko3d does not report.
# deko3d's memory block destroy is wrapped to note the GPU range that goes,
# for the GPU fault report (nvn_dk.c).
# P3R fork: FFmpeg's nvtegra (H.264 movies, src/runtime/movie_h264.c) would
# open mm:u, a pcv session, and scale the NVDEC clock; its mm:u calls and its
# clock scaling are movie_h264.c's stand-ins (no session, no clock request).
FRONT_LDFLAGS := -Wl,--wrap=__libnx_exception_entry -Wl,--wrap=nvioctlChannel_KickoffPb \
                 -Wl,--wrap=dkMemBlockDestroy -Wl,--wrap=dkCmdBufBindShaders \
                 -Wl,--wrap=mmuInitialize -Wl,--wrap=mmuExit -Wl,--wrap=mmuRequestInitialize \
                 -Wl,--wrap=mmuRequestFinalize -Wl,--wrap=mmuRequestGet \
                 -Wl,--wrap=mmuRequestSetAndWait -Wl,--wrap=av_nvtegra_dfs_init \
                 -Wl,--wrap=av_nvtegra_dfs_update -Wl,--wrap=av_nvtegra_dfs_uninit
# GLSL compiled for Maxwell with uam and embedded (*_vsh.glsl vertex,
# *_fsh.glsl fragment, *_gsh.glsl geometry, *_csh.glsl compute): the
# graphics self-test's own shaders.
SHADERS     := ../src/runtime/shaders
# libvpx's decoder subset, built below as a static library of its own.
# FFmpeg's libavcodec as installed (devkitPro's switch-ffmpeg) and libo2nav.a,
# a copy of its libavutil.a built below.
FRONT_LIBS  := -lavcodec -lo2nav -lo2nvpx -ldeko3d -lz -lm
else
$(error FRONT must be game; the settings app is scripts/build-settings.sh)
endif

ARCH        := -march=armv8-a -mtune=cortex-a57 -mtp=soft -fPIE

CFLAGS      := -g -Wall -Wextra -Wno-unused-parameter -O2 \
               -ffunction-sections -fdata-sections -std=gnu11 \
               -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 \
               $(ARCH) $(DEFINES)
CFLAGS      += $(INCLUDE) -D__SWITCH__
ifneq ($(wildcard $(abspath $(TOPDIR)/../external/bin/o2n-uam)),)
CFLAGS      += -DO2N_UAM_PATCHED=1
endif
# The same source gives the same bytes, whatever folder it lies in (cygpath: a compiler of Windows sees another name for it).
ROOT_        := $(abspath $(TOPDIR)/..)
MAP          := -ffile-prefix-map=$(ROOT_)=runtime $(addprefix -ffile-prefix-map=,$(addsuffix =runtime,$(shell cygpath -m $(ROOT_) 2>/dev/null)))
CFLAGS      += $(MAP)
CXXFLAGS    := $(CFLAGS) -fno-rtti -fno-exceptions
ASFLAGS     := -g $(ARCH) $(MAP)
# A build is named by the checksum of its source (the log's first line says it): the same source has the same name, whoever built it.
SRC_ID      := $(shell cd $(ROOT_) && find app/Makefile include src third_party -type f ! -name '*.md' | LC_ALL=C sort | tr '\n' '\0' | xargs -0 sha1sum | tr -d '*' | tr -s ' ' | sha1sum | cut -c1-40)
LDFLAGS     = -specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,--build-id=0x$(SRC_ID) \
              -Wl,-Map,$(notdir $*.map) $(FRONT_LDFLAGS)

LIBS        := $(FRONT_LIBS) -lnx
LIBDIRS     := $(PORTLIBS) $(LIBNX)

ifeq ($(O2N_INNER),)
#---------------------------------------------------------------------------------
export OUTPUT       := $(CURDIR)/../build/$(TARGET)
export TOPDIR       := $(CURDIR)
export VPATH        := $(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) \
                       $(foreach dir,$(DATA),$(CURDIR)/$(dir)) \
                       $(foreach dir,$(SHADERS),$(CURDIR)/$(dir))
export DEPSDIR      := $(CURDIR)/$(BUILD)

CFILES      := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES    := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
SFILES      := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))
BINFILES    := $(foreach dir,$(DATA),$(notdir $(wildcard $(dir)/*.*)))
GLSLFILES   := $(foreach dir,$(SHADERS),$(notdir $(wildcard $(dir)/*.glsl)))
BINFILES    += $(GLSLFILES:.glsl=.dksh)
# The upscaler passes' tone-mapped variants (o2n/upscale.h): each
# up*_fsh.glsl again with O2N_TM defined, as up*tm_fsh (rule below).
BINFILES    += $(patsubst %_fsh.glsl,%tm_fsh.dksh,$(filter up%_fsh.glsl,$(GLSLFILES)))

ifeq ($(strip $(CPPFILES)),)
    export LD := $(CC)
else
    export LD := $(CXX)
endif

export OFILES_BIN  := $(addsuffix .o,$(BINFILES))
export OFILES_SRC  := $(CPPFILES:.cpp=.o) $(CFILES:.c=.o) $(SFILES:.s=.o)
export OFILES      := $(OFILES_BIN) $(OFILES_SRC)
export HFILES_BIN  := $(addsuffix .h,$(subst .,_,$(BINFILES)))

export INCLUDE     := $(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
                      $(foreach dir,$(LIBDIRS),-I$(dir)/include) \
                      -I$(CURDIR)/$(BUILD)
export LIBPATHS    := $(foreach dir,$(LIBDIRS),-L$(dir)/lib)

ifeq ($(FRONT),game)
export APP_JSON    := $(TOPDIR)/$(CONFIG_JSON)
endif
export NROFLAGS    += --nacp=$(OUTPUT).nacp
export FRONT

.PHONY: $(BUILD) clean all

all: $(BUILD)

# The runtime holds no commit name: its log names the build by its linker
# build ID (the NSO's module ID). A commit that leaves the runtime's code
# alone then leaves its bytes alone, and the desktop app asks for no title
# rebuild.
$(BUILD):
	@mkdir -p $@ $(dir $(OUTPUT))
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile FRONT=$(FRONT) O2N_INNER=1
ifeq ($(FRONT),game)
endif

clean:
	@echo clean ...
	@rm -rf $(BUILD) $(OUTPUT).nro $(OUTPUT).nso $(OUTPUT).npdm \
	        $(OUTPUT).nacp $(OUTPUT).pfs0 $(OUTPUT).elf

else
#---------------------------------------------------------------------------------
.PHONY: all

DEPENDS := $(OFILES:.o=.d)

ifeq ($(FRONT),game)
all: $(OUTPUT).nso $(OUTPUT).npdm
$(OUTPUT).nso:  $(OUTPUT).elf
else
all: $(OUTPUT).nro
$(OUTPUT).nro:  $(OUTPUT).elf $(OUTPUT).nacp
endif
$(OUTPUT).elf:  $(OFILES)

$(OFILES_SRC): $(HFILES_BIN)

# Code that runs on game threads (SVC gate, IPC trace, crash handler and the
# helpers they call) must not touch SIMD/FP registers or call newlib. The RomFS
# builder in romfs.o calls newlib, but only on the launcher thread at boot;
# its span lookup runs on game threads.
GAME_THREAD_OBJS := gate.o ipc.o iface.o gfx.o crash.o log.o util.o romfs.o romfs_io.o \
                    commit.o nvn_cmd.o s2only.o gamelog.o zerofill.o addons.o
$(GAME_THREAD_OBJS): CFLAGS += -mgeneral-regs-only -fno-tree-loop-distribute-patterns
# The NVN entry points (nvn.o, with the format table) run on game threads too,
# but take floats, so they keep FP registers. They call no libnx or newlib
# function other than memcpy/memset. The movie
# decoder's methods (movie.o, with the protocol core and the picture
# conversion, which uses NEON) likewise, and so do nn::codec's decoder entry
# points (vdec.o, with their protocol core).
nvn.o nvn_fmt.o nvn_vmap.o movie.o movie_core.o yuv.o vdec.o vdec_core.o: CFLAGS += -fno-tree-loop-distribute-patterns
# P3R fork (sf108): the port menu's parts marked "game thread" (its pad wraps and the stop) likewise; the rest of
# port_menu.o runs on a thread of the runtime.
port_menu.o: CFLAGS += -fno-tree-loop-distribute-patterns
# P3R fork (sf544): the AES instructions of the A57; -O3 for the loop of libdeflate it lives by.
unpack.o: CFLAGS += -march=armv8-a+crc+crypto -O3 -Wno-sign-compare
# P3R fork (7.32): Zstandard as its authors wrote it, in one file with what calls it.
untight.o: CFLAGS += -march=armv8-a+crc+crypto -O3 -Wno-all -Wno-extra -Wno-sign-compare -Wno-unused-function
# Graphics hooks log their caller's backtrace from their own frame record.
gfx.o: CFLAGS += -fno-omit-frame-pointer

ifeq ($(FRONT),game)
# libvpx (third_party/libvpx: upstream's VP8 / VP9 decoder subset, unmodified),
# as libo2nvpx.a. Upstream code: its warnings are off and so are its
# assertions. vpx_thread.c is left out: movie_vpx.c defines libvpx's worker
# interface on libnx threads (and newlib's unistd.h declares a sync() that
# clashes with that file's). vpx_mem.c's malloc / free become movie_vpx.c's
# o2n_vpx_malloc / o2n_vpx_free, which take big blocks from the GPU arena.
VPX_DIR    := $(TOPDIR)/../third_party/libvpx
VPX_SRC    := $(filter-out $(VPX_DIR)/vpx_util/vpx_thread.c,$(shell find $(VPX_DIR) -name '*.c'))
VPX_OBJ    := $(patsubst $(VPX_DIR)/%.c,vpx/%.o,$(VPX_SRC))
VPX_CFLAGS := -O2 $(ARCH) -ffunction-sections -fdata-sections -D__SWITCH__ -DNDEBUG -w \
              -I$(VPX_DIR) -I$(VPX_DIR)/config $(foreach dir,$(LIBDIRS),-I$(dir)/include)
vpx/vpx_mem/vpx_mem.o: VPX_CFLAGS += -Dmalloc=o2n_vpx_malloc -Dfree=o2n_vpx_free
vpx/%.o: $(VPX_DIR)/%.c
	@mkdir -p $(dir $@)
	@$(CC) $(VPX_CFLAGS) -MMD -MP -c $< -o $@
libo2nvpx.a: $(VPX_OBJ)
	@echo $(notdir $@)
	@rm -f $@
	@$(AR) rcs $@ $^
$(OUTPUT).elf: libo2nvpx.a
LIBPATHS   += -L$(CURDIR)

# libo2nav.a: FFmpeg's libavutil.a with nvtegra.o's aligned_alloc / free
# renamed to movie_h264.c's o2n_av_map_alloc / o2n_av_map_free, so NVDEC
# surfaces (3 MiB each at 1080p) come from the GPU arena, not the 64 MiB heap.
AV_UTIL    := $(PORTLIBS)/lib/libavutil.a
libo2nav.a: $(AV_UTIL)
	@echo $(notdir $@)
	@rm -rf o2nav && mkdir -p o2nav
	@cd o2nav && $(AR) x $(AV_UTIL) nvtegra.o
	@$(OBJCOPY) --redefine-sym aligned_alloc=o2n_av_map_alloc \
	            --redefine-sym free=o2n_av_map_free o2nav/nvtegra.o
	@cp $(AV_UTIL) $@
	@$(AR) rs $@ o2nav/nvtegra.o
$(OUTPUT).elf: libo2nav.a
movie_vpx.o vdec_vpx.o: CFLAGS += -I$(VPX_DIR) -I$(VPX_DIR)/config
-include $(VPX_OBJ:.o=.d)

# deko3d 0.5.0's command buffer (third_party/deko3d, upstream's file) with
# o2n-deko3d.patch applied here (its clear fix), built with the flags of
# deko3d's release build. Linked ahead of -ldeko3d, it replaces the
# library's dk_cmdbuf.o (it defines all of that member's symbols).
DK_DIR      := $(TOPDIR)/../third_party/deko3d
DK_CXXFLAGS := $(MAP) -g -Wall -ffunction-sections -fdata-sections -O2 $(ARCH) \
               -fpredictive-commoning -fgcse-after-reload -ftree-loop-distribution \
               -ftree-loop-distribute-patterns -ftree-vectorize -floop-interchange \
               -fsplit-paths -fvect-cost-model=cheap -ftree-partial-pre \
               -DNDEBUG=1 -D__SWITCH__ -D__DK_INTERNAL__ -fno-rtti -fno-exceptions \
               -std=gnu++17 -I$(DK_DIR)/source $(foreach dir,$(LIBDIRS),-I$(dir)/include)
o2n_dk_cmdbuf.cpp: $(DK_DIR)/source/dk_cmdbuf.cpp $(DK_DIR)/o2n-deko3d.patch
	@echo o2n-deko3d.patch
	@patch -s --fuzz=0 --no-backup-if-mismatch -r - -o $@ $< $(DK_DIR)/o2n-deko3d.patch
o2n_dk_cmdbuf.o: o2n_dk_cmdbuf.cpp
	@echo $(notdir $<)
	@$(CXX) $(DK_CXXFLAGS) -MMD -MP -c $< -o $@
OFILES      += o2n_dk_cmdbuf.o
$(OUTPUT).elf: o2n_dk_cmdbuf.o
-include o2n_dk_cmdbuf.d
# deko3d's zcull size (maxwell/gpu_3d_zcull.cpp, the library's
# gpu_3d_zcull.o: one function) with o2n-deko3d-zcull.patch: the layer size
# in 16 bits, as Switch 1 NVN writes it.
o2n_dk_zcull.cpp: $(DK_DIR)/source/maxwell/gpu_3d_zcull.cpp $(DK_DIR)/o2n-deko3d-zcull.patch
	@echo o2n-deko3d-zcull.patch
	@patch -s --fuzz=0 --no-backup-if-mismatch -r - -o $@ $< $(DK_DIR)/o2n-deko3d-zcull.patch
o2n_dk_zcull.o: o2n_dk_zcull.cpp
	@echo $(notdir $<)
	@$(CXX) $(DK_CXXFLAGS) -I$(DK_DIR)/source/maxwell -MMD -MP -c $< -o $@
OFILES      += o2n_dk_zcull.o
$(OUTPUT).elf: o2n_dk_zcull.o
-include o2n_dk_zcull.d
endif

%.bin.o %_bin.h : %.bin
	@echo $(notdir $<)
	@$(bin2o)

# The present upscalers' shaders (up*.glsl) are compiled with Ounce2NX's
# uam (make shader-tools) when it is built: the stock uam dual-issues
# texture instructions as the second of a pair, which miscompiles
# texture-heavy shaders (docs/building.md). The runtime turns the upscalers
# off when built without it (O2N_UAM_PATCHED). The self-test and bench
# shaders keep the stock uam they were checked with on the console.
O2N_UAM := $(abspath $(TOPDIR)/../external/bin/o2n-uam)
UAM := $(DEVKITPRO)/tools/bin/uam
up%.dksh: UAM := $(if $(wildcard $(O2N_UAM)),$(O2N_UAM),$(DEVKITPRO)/tools/bin/uam)
# Which uam that is ("o2n" or "stock") stays in the file uam-kind, written
# only when it changes. The upscaler shaders and nvn_upscale.o (the one user
# of O2N_UAM_PATCHED) depend on it: Ounce2NX's uam built after a first make
# rebuilds them at the next make.
O2N_UAM_KIND := $(if $(wildcard $(O2N_UAM)),o2n,stock)
ifneq ($(file < uam-kind),$(O2N_UAM_KIND))
$(file > uam-kind,$(O2N_UAM_KIND))
endif
ifeq ($(O2N_UAM_KIND),stock)
$(info Ounce2NX's uam is not built (make shader-tools): this runtime keeps its present upscalers off)
endif
UP_DKSH := $(patsubst %.glsl,%.dksh,$(notdir $(wildcard $(TOPDIR)/../src/runtime/shaders/up*.glsl)))
UP_DKSH += $(patsubst %_fsh.glsl,%tm_fsh.dksh,$(notdir $(wildcard $(TOPDIR)/../src/runtime/shaders/up*_fsh.glsl)))
$(UP_DKSH) nvn_upscale.o: uam-kind
# A tone-mapped variant's source: the pass's, with O2N_TM defined after
# its #version line. Kept in the build folder.
.PRECIOUS: %tm_fsh.glsl
%tm_fsh.glsl: %_fsh.glsl
	@{ head -n 1 $<; echo '#define O2N_TM'; tail -n +2 $<; } > $@
%_vsh.dksh: %_vsh.glsl
	@echo $(notdir $<)
	@$(UAM) -s vert -o $@ $<
%_fsh.dksh: %_fsh.glsl
	@echo $(notdir $<)
	@$(UAM) -s frag -o $@ $<
%_gsh.dksh: %_gsh.glsl
	@echo $(notdir $<)
	@$(UAM) -s geom -o $@ $<
%_csh.dksh: %_csh.glsl
	@echo $(notdir $<)
	@$(UAM) -s comp -o $@ $<
%.dksh.o %_dksh.h : %.dksh
	@echo $(notdir $<)
	@$(bin2o)

-include $(DEPENDS)

endif
