#---------------------------------------------------------------------------------
# Nintendo 3DS build (devkitARM + libctru + citro3d).
#
#   make            -> gothic3ds.3dsx (+ .smdh)
#   make cia        -> gothic3ds.cia (a HOME menu application, New 3DS)
#   make clean
#
# The PC tools and the PC runtime are built with CMake instead, see README.md.
# This follows the stock devkitPro 3DS template; the vertex shader is shipped
# pre-assembled (platform/3ds/world_shbin.h), so picasso is not required.
#---------------------------------------------------------------------------------
.SUFFIXES:

ifeq ($(strip $(DEVKITARM)),)
$(error "Please set DEVKITARM in your environment. export DEVKITARM=<path to>devkitARM")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITARM)/3ds_rules

# OPENGOTHIC=1 (default) builds the unmodified OpenGothic logic (g3og) plus
# the port/opengothic Tempest adapter and runs runOpenGothic3ds() in main.cpp.
# OPENGOTHIC=0 keeps the legacy own-engine entry for comparison.
OPENGOTHIC      ?= 1

TARGET          := gothic3ds
BUILD           := build-3ds
SOURCES         := core/src engine platform/3ds third_party/lz4
INCLUDES        := core/include engine platform/3ds third_party/lz4
# lz4hc is the (PC-only) compressor; the console only ever decompresses.
EXCLUDE_SOURCES := lz4hc.c

# Recursive wildcard for the upstream OpenGothic/ZenKit/Bullet/DirectMusic
# source trees.
rwildcard = $(foreach d,$(wildcard $1*),$(call rwildcard,$d/,$2)$(filter $(subst *,%,$2),$d))

APP_TITLE       := Gothic 3DS
APP_DESCRIPTION := ZenGin world runtime (stage 0)
APP_AUTHOR      := gothic3ds contributors

#---------------------------------------------------------------------------------
ARCH     := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft

# -fno-math-errno: sqrtf and friends become the VFP's own instruction instead of a library call that sets errno
# (nothing here reads errno). `make LTO=1` turns on -O3 and link-time optimisation (slower to build, to be measured).
# Newlib on 32-bit ARM typedefs int32_t/uint32_t as long/unsigned long while
# OpenGothic/ZenKit/Tempest use std::same_as<int32_t,int>, std::clamp with 0u
# and int/uint32 overloads. Both types are 32-bit with identical ABI on ARM;
# compiling every C++ translation unit with int/unsigned keeps the templates
# and C++ linkage consistent.
INT32_FLAGS := -U__INT32_TYPE__ -D__INT32_TYPE__=int -U__UINT32_TYPE__ -D__UINT32_TYPE__=unsigned

CFLAGS   := -g -Wall -O2 -fno-math-errno -mword-relocations -ffunction-sections $(ARCH)
CFLAGS   += $(INCLUDE) -D__3DS__
CXXFLAGS := $(CFLAGS) -Wextra -fno-rtti -fno-exceptions -std=gnu++17 $(INT32_FLAGS)
ASFLAGS  := -g $(ARCH)
LDFLAGS   = -specs=3dsx.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map)

OG_DIR       := $(TOPDIR)/third_party/OpenGothic
OG_ZENKIT    := $(OG_DIR)/lib/ZenKit
OG_BUILD     := $(TOPDIR)/$(BUILD)/og
OG_SRC       := $(TOPDIR)/$(BUILD)/og_src
OG_BVH       := BulletCollision/BroadphaseCollision/btQuantizedBvh.h
OG_CPPS      :=
OG_CCS       :=
OG_CS        :=
OG_INCLUDES  :=
OG_CPPFLAGS  :=
OG_CXXFLAGS  :=
OG_CFLAGS    :=
OG_OBJS      :=

ifeq ($(OPENGOTHIC),1)
CXXFLAGS += -DG3DS_OPENGOTHIC_RUNTIME
LDFLAGS  += -Wl,--wrap=malloc -Wl,--wrap=free -Wl,--wrap=calloc -Wl,--wrap=realloc -Wl,--wrap=malloc_usable_size -Wl,--wrap=memalign -Wl,--wrap=linearAlloc
LDFLAGS  += -Wl,--wrap=linearFree -Wl,--wrap=linearMemAlign -Wl,--wrap=linearSpaceFree -Wl,--wrap=linearGetSize
INCLUDES += port/opengothic/src port/opengothic/compat

# OpenGothic is built from an out-of-tree copy so the port-side compatibility
# overlay for utils/string_frm.h (see compat/upstream/) does not touch the
# upstream submodule.
OG_COMMON_REL := $(patsubst $(OG_DIR)/common/%,%,$(call rwildcard,$(OG_DIR)/common/,*.cpp))
OG_COMMON_REL := $(filter-out graphics/instancestorage.cpp world/world.cpp,$(OG_COMMON_REL))
OG_CPPS += $(addprefix $(BUILD)/og_src/common/,$(OG_COMMON_REL))
OG_CCS  += $(filter-out %/MmapPosix.cc %/MmapWin32.cc $(patsubst $(TOPDIR)/%,%,$(OG_ZENKIT)/src/Vfs.cc),$(patsubst $(TOPDIR)/%,%,$(call rwildcard,$(OG_ZENKIT)/src/,*.cc)))
# Use port-side ZenKit VM/script sources for 3DS optimizations.
OG_CCS  := $(filter-out third_party/OpenGothic/lib/ZenKit/src/DaedalusScript.cc third_party/OpenGothic/lib/ZenKit/src/DaedalusVm.cc third_party/OpenGothic/lib/ZenKit/src/Mesh.cc third_party/OpenGothic/lib/ZenKit/src/world/BspTree.cc third_party/OpenGothic/lib/ZenKit/src/World.cc third_party/OpenGothic/lib/ZenKit/src/archive/ArchiveBinary.cc,$(OG_CCS))
OG_CCS  += port/opengothic/3ds/zenkit/DaedalusScript.cc port/opengothic/3ds/zenkit/DaedalusVm.cc port/opengothic/3ds/zenkit/Mesh.cc port/opengothic/3ds/zenkit/BspTree.cc port/opengothic/3ds/zenkit/World.cc port/opengothic/3ds/zenkit/ArchiveBinary.cc
OG_CPPS += $(patsubst $(TOPDIR)/%,%,$(wildcard $(OG_ZENKIT)/vendor/libsquish/*.cpp))
OG_CPPS += $(patsubst $(TOPDIR)/%,%,$(call rwildcard,$(OG_DIR)/lib/bullet3/src/BulletDynamics/,*.cpp))
OG_CPPS += $(patsubst $(TOPDIR)/%,%,$(call rwildcard,$(OG_DIR)/lib/bullet3/src/BulletCollision/,*.cpp))
OG_CPPS += $(patsubst $(TOPDIR)/%,%,$(call rwildcard,$(OG_DIR)/lib/bullet3/src/LinearMath/,*.cpp))
OG_CS   += $(patsubst $(TOPDIR)/%,%,$(call rwildcard,$(OG_DIR)/lib/dmusic/src/,*.c))
OG_CS   += $(patsubst $(TOPDIR)/%,%,$(call rwildcard,$(OG_DIR)/lib/dmusic/vendor/TinySoundFont/,*.c))
OG_CS   += third_party/OpenGothic/lib/miniz/miniz.c

OG_CPPS += port/opengothic/src/tempest_headless.cpp \
           port/opengothic/src/tempest_port_backend.cpp \
           port/opengothic/src/og_archolos.cpp \
           port/opengothic/src/pak_vfs.cpp \
           port/opengothic/src/baked_world.cpp \
           port/opengothic/src/baked_model.cpp \
           port/opengothic/src/og_runtime.cpp \
           port/opengothic/src/og_world.cpp \
           port/opengothic/src/og_collision.cpp \
           port/opengothic/src/og_vob_collision.cpp \
           port/opengothic/src/og_loadstats.cpp \
           port/opengothic/src/og_terrain.cpp \
           port/opengothic/src/og_ui.cpp \
           port/opengothic/src/og_instancestorage.cpp \
           port/opengothic/src/og_presenter.cpp \
           port/opengothic/src/og_legacy.cpp \
           port/opengothic/src/zenkit_vfs_3ds.cpp \
           third_party/rg_etc1/rg_etc1.cpp

# Pure Tempest engine files (the renderer/UI part is supplied by
# port/opengothic/src/tempest_{headless,port_backend}.cpp).
OG_CPPS += third_party/OpenGothic/lib/Tempest/Engine/math/matrix.cpp \
           third_party/OpenGothic/lib/Tempest/Engine/utility/dir.cpp \
           third_party/OpenGothic/lib/Tempest/Engine/utility/textcodec.cpp \
           third_party/OpenGothic/lib/Tempest/Engine/io/idevice.cpp \
           third_party/OpenGothic/lib/Tempest/Engine/io/odevice.cpp \
           third_party/OpenGothic/lib/Tempest/Engine/io/memreader.cpp \
           third_party/OpenGothic/lib/Tempest/Engine/io/memwriter.cpp \
           third_party/OpenGothic/lib/Tempest/Engine/io/rfile.cpp \
           third_party/OpenGothic/lib/Tempest/Engine/io/wfile.cpp \
           third_party/OpenGothic/lib/Tempest/Engine/exceptions/exception.cpp \
           third_party/OpenGothic/lib/Tempest/Engine/gapi/abstractgraphicsapi.cpp \
           third_party/OpenGothic/lib/Tempest/Engine/graphics/shader.cpp \
           third_party/OpenGothic/lib/Tempest/Engine/graphics/texture2d.cpp \
           third_party/OpenGothic/lib/Tempest/Engine/graphics/attachment.cpp \
           third_party/OpenGothic/lib/Tempest/Engine/graphics/commandbuffer.cpp \
           third_party/OpenGothic/lib/Tempest/Engine/graphics/videobuffer.cpp \
           third_party/OpenGothic/lib/Tempest/Engine/graphics/descriptorarray.cpp \
           third_party/OpenGothic/lib/Tempest/Engine/graphics/fence.cpp \
           third_party/OpenGothic/lib/Tempest/Engine/graphics/renderpipeline.cpp \
           third_party/OpenGothic/lib/Tempest/Engine/graphics/computepipeline.cpp \
           third_party/OpenGothic/lib/Tempest/Engine/graphics/swapchain.cpp \
           third_party/OpenGothic/lib/Tempest/Engine/graphics/accelerationstructure.cpp \
           third_party/OpenGothic/lib/Tempest/Engine/graphics/encoder.cpp

OG_OBJS := $(OG_CPPS:%.cpp=$(OG_BUILD)/%.o) $(OG_CCS:%.cc=$(OG_BUILD)/%.o) $(OG_CS:%.c=$(OG_BUILD)/%.o)

OG_INCLUDES := \
	-I$(TOPDIR)/port/opengothic/3ds/zenkit/include \
	-I$(TOPDIR)/port/opengothic/src \
	-I$(TOPDIR)/port/opengothic/compat \
	-I$(OG_SRC)/common \
	-I$(OG_DIR)/common \
	-I$(OG_DIR)/game \
	-I$(OG_DIR)/lib/Tempest/Engine/include \
	-I$(OG_DIR)/lib/Tempest/Engine \
	-I$(OG_SRC) \
	-I$(OG_DIR)/lib/bullet3/src \
	-I$(OG_DIR)/lib/miniz \
	-I$(OG_DIR)/lib/rapidjson/include \
	-I$(OG_DIR)/lib/TinySoundFont \
	-I$(OG_DIR)/lib/dmusic/include \
	-I$(OG_DIR)/lib/dmusic/src \
	-I$(OG_DIR)/lib/dmusic/vendor/TinySoundFont \
	-I$(OG_DIR)/lib/edd-dbg/include \
	-I$(OG_ZENKIT)/include \
	-I$(OG_ZENKIT)/src \
	-I$(OG_ZENKIT)/vendor/libsquish \
	-I$(TOPDIR)/engine \
	-I$(TOPDIR)/platform/3ds \
	-I$(TOPDIR)/core/include \
	-I$(TOPDIR)/third_party/stb \
	-I$(TOPDIR)/third_party/rg_etc1

OG_CPPFLAGS := -D_USE_MATH_DEFINES -DDM_STATIC=1 -DDM_BUILD=1 -DC11THREADS_NO_TIMED_MUTEX -DMINIZ_NO_STDIO -DZKNO_REM=1 -D_ZKEXPORT=1
ifneq ($(G3DS_OG_PROFILE),)
OG_CPPFLAGS += -DG3DS_OG_PROFILE
endif
OG_CXXFLAGS := $(CFLAGS) -Wextra -std=gnu++20 -fexceptions -frtti -include $(TOPDIR)/port/opengothic/compat/og_3ds_compat.h $(INT32_FLAGS) -Wno-deprecated-declarations -Wno-unused-parameter -Wno-ignored-qualifiers
OG_CFLAGS   := $(CFLAGS) -std=gnu11 $(INT32_FLAGS) -Wno-error=incompatible-pointer-types
# dmusic's C sources use its vendored TinySoundFont, while OpenGothic's
# common/dmusic uses lib/TinySoundFont (two different tsf.h revisions).
OG_C_INCLUDES := -I$(OG_DIR)/lib/dmusic/vendor/TinySoundFont $(filter-out -I$(OG_DIR)/lib/TinySoundFont,$(OG_INCLUDES))
endif

ifeq ($(LTO),1)
CFLAGS      += -O3 -flto
CXXFLAGS    += -O3 -flto
OG_CXXFLAGS += -O3 -flto
OG_CFLAGS   += -O3 -flto
LDFLAGS     += -O3 -flto
endif

LIBS     := -lcitro3d -lopendsp -lctru -lm $(if $(filter 1,$(OPENGOTHIC)),-lstdc++fs,)
LIBDIRS  := $(CTRULIB) $(TOPDIR)/third_party/opendsp/library

#---------------------------------------------------------------------------------
ifneq ($(BUILD),$(notdir $(CURDIR)))
#---------------------------------------------------------------------------------

export OUTPUT  := $(CURDIR)/$(TARGET)
export TOPDIR  := $(CURDIR)
export VPATH   := $(foreach dir,$(SOURCES),$(CURDIR)/$(dir))
export DEPSDIR := $(CURDIR)/$(BUILD)

CFILES   := $(filter-out $(EXCLUDE_SOURCES),$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c))))
CPPFILES := $(filter-out $(EXCLUDE_SOURCES),$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp))))

export LD       := $(CXX)
export OFILES   := $(CPPFILES:.cpp=.o) $(CFILES:.c=.o) $(if $(filter 1,$(OPENGOTHIC)),$(OG_OBJS),)
export INCLUDE  := $(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
                   $(foreach dir,$(LIBDIRS),-I$(dir)/include) \
                   -I$(CURDIR)/$(BUILD)
export LIBPATHS := $(foreach dir,$(LIBDIRS),-L$(dir)/lib)

ifeq ($(strip $(ICON)),)
	icons := $(wildcard *.png)
	ifneq (,$(findstring $(TARGET).png,$(icons)))
		export APP_ICON := $(TOPDIR)/$(TARGET).png
	else
		ifneq (,$(findstring icon.png,$(icons)))
			export APP_ICON := $(TOPDIR)/icon.png
		endif
	endif
else
	export APP_ICON := $(TOPDIR)/$(ICON)
endif

export _3DSXFLAGS += --smdh=$(CURDIR)/$(TARGET).smdh

.PHONY: all clean cia

all: $(BUILD)
ifeq ($(OPENGOTHIC),1)
	@mkdir -p $(OG_SRC)/common
	@cp -a -u $(OG_DIR)/common/. $(OG_SRC)/common/
	@cp -p $(TOPDIR)/port/opengothic/compat/upstream/utils/string_frm.h $(OG_SRC)/common/utils/string_frm.h
	@cp -p $(TOPDIR)/port/opengothic/3ds/graphics/mesh/pose.* $(OG_SRC)/common/graphics/mesh/
	@cp -p $(TOPDIR)/port/opengothic/3ds/graphics/mesh/animation.* $(OG_SRC)/common/graphics/mesh/
	@cp -p $(TOPDIR)/port/opengothic/3ds/graphics/mesh/animmath.cpp $(OG_SRC)/common/graphics/mesh/animmath.cpp
	@cp -p $(TOPDIR)/port/opengothic/3ds/graphics/mesh/animationsolver.* $(OG_SRC)/common/graphics/mesh/
	@cp -p $(TOPDIR)/port/opengothic/3ds/graphics/mesh/protomesh.* $(OG_SRC)/common/graphics/mesh/
	@cp -p $(TOPDIR)/port/opengothic/3ds/graphics/meshobjects.cpp $(OG_SRC)/common/graphics/
	@cp -p $(TOPDIR)/port/opengothic/3ds/graphics/objvisual.* $(OG_SRC)/common/graphics/
	@cp -p $(TOPDIR)/port/opengothic/3ds/graphics/mdlvisual.* $(OG_SRC)/common/graphics/
	@cp -p $(TOPDIR)/port/opengothic/3ds/graphics/visualobjects.* $(OG_SRC)/common/graphics/
	@cp -p $(TOPDIR)/port/opengothic/3ds/utils/workers.cpp $(OG_SRC)/common/utils/workers.cpp
	@cp -p $(TOPDIR)/port/opengothic/3ds/resources.cpp $(OG_SRC)/common/resources.cpp
	@cp -p $(TOPDIR)/port/opengothic/3ds/resources.h $(OG_SRC)/common/resources.h
	@cp -p $(TOPDIR)/port/opengothic/3ds/world/waymatrix.h $(OG_SRC)/common/world/waymatrix.h
	@cp -p $(TOPDIR)/port/opengothic/3ds/world/waymatrix.cpp $(OG_SRC)/common/world/waymatrix.cpp
	@cp -p $(TOPDIR)/port/opengothic/3ds/world/aiqueue.h $(OG_SRC)/common/world/aiqueue.h
	@cp -p $(TOPDIR)/port/opengothic/3ds/world/aiqueue.cpp $(OG_SRC)/common/world/aiqueue.cpp
	@cp -p $(TOPDIR)/port/opengothic/3ds/world/collisionzone.h $(OG_SRC)/common/world/collisionzone.h
	@cp -p $(TOPDIR)/port/opengothic/3ds/world/worldsound.h $(OG_SRC)/common/world/worldsound.h
	@cp -p $(TOPDIR)/port/opengothic/3ds/world/worldsound.cpp $(OG_SRC)/common/world/worldsound.cpp
	@cp -p $(TOPDIR)/port/opengothic/3ds/world/worldobjects.h $(OG_SRC)/common/world/worldobjects.h
	@cp -p $(TOPDIR)/port/opengothic/3ds/world/world.h $(OG_SRC)/common/world/world.h
	@cp -p $(TOPDIR)/port/opengothic/3ds/world/worldobjects.cpp $(OG_SRC)/common/world/worldobjects.cpp
	@cp -p $(TOPDIR)/port/opengothic/3ds/game/gamesession.cpp $(OG_SRC)/common/game/gamesession.cpp
	@cp -p $(TOPDIR)/port/opengothic/3ds/game/gamescript.cpp $(OG_SRC)/common/game/gamescript.cpp
	@cp -p $(TOPDIR)/port/opengothic/3ds/game/definitions/svmdefinitions.cpp $(OG_SRC)/common/game/definitions/svmdefinitions.cpp
	@cp -p $(TOPDIR)/port/opengothic/3ds/game/inventory.cpp $(OG_SRC)/common/game/inventory.cpp
	@cp -p $(TOPDIR)/port/opengothic/3ds/game/dialogindex.h $(OG_SRC)/common/game/
	@grep -q '^#include "dialogindex.h"' $(OG_SRC)/common/game/asyncspeech.h || sed -i '1i#include "dialogindex.h"' $(OG_SRC)/common/game/asyncspeech.h
	@grep -q 'DialogIndex outputUnits;' $(OG_SRC)/common/game/asyncspeech.h || sed -i '/explicit AsyncSpeech/i\    DialogIndex outputUnits;' $(OG_SRC)/common/game/asyncspeech.h
	@grep -q 'outputUnits.active()' $(OG_SRC)/common/game/asyncspeech.cpp || sed -i '/auto block = dialogs.block_by_name/i\  if(outputUnits.active()) {\n    std::lock_guard lock(sync);\n    return outputUnits.find(id);\n    }' $(OG_SRC)/common/game/asyncspeech.cpp
	@grep -q 'outputUnits.textLength' $(OG_SRC)/common/game/asyncspeech.cpp || sed -i '/^  return messageTextTime(messageByName(id));/i\  size_t length = 0;\n  if(outputUnits.active() && outputUnits.textLength(id,length))\n    return std::min(uint32_t(float(length)*viewTimePerChar),16000u);' $(OG_SRC)/common/game/asyncspeech.cpp
	@grep -q 'if(duration==0)' $(OG_SRC)/common/game/asyncspeech.cpp || sed -i '/const auto duration = uint32_t(messageSound(id,true)->timeLength());/a\  if(duration==0) {\n    size_t length = 0;\n    if(outputUnits.active() && outputUnits.textLength(id,length))\n      return std::min(uint32_t(float(length)*viewTimePerChar),16000u);\n    }' $(OG_SRC)/common/game/asyncspeech.cpp
	@cp -p $(TOPDIR)/port/opengothic/3ds/game/movealgo.h $(OG_SRC)/common/game/movealgo.h
	@cp -p $(TOPDIR)/port/opengothic/3ds/game/movealgo.cpp $(OG_SRC)/common/game/movealgo.cpp
	@cp -p $(TOPDIR)/port/opengothic/3ds/game/serialize.cpp $(OG_SRC)/common/game/serialize.cpp
	@cp -p $(TOPDIR)/port/opengothic/3ds/game/compatibility/mem32.h $(OG_SRC)/common/game/compatibility/mem32.h
	@cp -p $(TOPDIR)/port/opengothic/3ds/game/compatibility/mem32.cpp $(OG_SRC)/common/game/compatibility/mem32.cpp
	@cp -p $(TOPDIR)/port/opengothic/3ds/game/compatibility/directmemory.h $(OG_SRC)/common/game/compatibility/directmemory.h
	@cp -p $(TOPDIR)/port/opengothic/3ds/game/compatibility/directmemory.cpp $(OG_SRC)/common/game/compatibility/directmemory.cpp
	@cp -p $(TOPDIR)/port/opengothic/3ds/game/compatibility/cpu32.cpp $(OG_SRC)/common/game/compatibility/cpu32.cpp
	@cp -p $(TOPDIR)/port/opengothic/3ds/world/objects/npc.h $(OG_SRC)/common/world/objects/npc.h
	@cp -p $(TOPDIR)/port/opengothic/3ds/world/objects/npc.cpp $(OG_SRC)/common/world/objects/npc.cpp
	@cp -p $(TOPDIR)/port/opengothic/3ds/world/objects/interactive.h $(OG_SRC)/common/world/objects/interactive.h
	@cp -p $(TOPDIR)/port/opengothic/3ds/world/objects/interactive.cpp $(OG_SRC)/common/world/objects/interactive.cpp
	@cp -p $(TOPDIR)/port/opengothic/3ds/world/objects/vob.cpp $(OG_SRC)/common/world/objects/vob.cpp
	@cp -p $(TOPDIR)/port/opengothic/3ds/world/objects/vobbundle.cpp $(OG_SRC)/common/world/objects/vobbundle.cpp
	@cp -p $(TOPDIR)/port/opengothic/3ds/world/objects/item.cpp $(OG_SRC)/common/world/objects/item.cpp
	@cp -p $(TOPDIR)/port/opengothic/3ds/world/triggers/cscamera.cpp $(OG_SRC)/common/world/triggers/cscamera.cpp
	@cp -p $(TOPDIR)/port/opengothic/3ds/world/objects/sound.h $(OG_SRC)/common/world/objects/sound.h
	@cp -p $(TOPDIR)/port/opengothic/3ds/world/objects/sound.cpp $(OG_SRC)/common/world/objects/sound.cpp
	@cp -p $(TOPDIR)/port/opengothic/3ds/physics/physicmeshshape.cpp $(OG_SRC)/common/physics/physicmeshshape.cpp
	@cp -p $(TOPDIR)/port/opengothic/3ds/physics/collisionworld.* $(OG_SRC)/common/physics/
	@cp -p $(TOPDIR)/port/opengothic/3ds/physics/physicvbo.h $(OG_SRC)/common/physics/physicvbo.h
	@cp -p $(TOPDIR)/port/opengothic/3ds/physics/dynamicworld.h $(OG_SRC)/common/physics/dynamicworld.h
	@cp -p $(TOPDIR)/port/opengothic/3ds/physics/dynamicworld.cpp $(OG_SRC)/common/physics/dynamicworld.cpp
	@mkdir -p $(dir $(OG_SRC)/$(OG_BVH))
	@sed 's/^#define MAX_NUM_PARTS_IN_BITS 4$$/#define MAX_NUM_PARTS_IN_BITS 12 \/\/ 3DS: 4096 sectors, 524288 triangles per sector/' $(OG_DIR)/lib/bullet3/src/$(OG_BVH) > $(OG_SRC)/$(OG_BVH).tmp
	@cmp -s $(OG_SRC)/$(OG_BVH).tmp $(OG_SRC)/$(OG_BVH) || cp $(OG_SRC)/$(OG_BVH).tmp $(OG_SRC)/$(OG_BVH)
	@rm -f $(OG_SRC)/$(OG_BVH).tmp
endif
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

$(BUILD):
	@mkdir -p $@

# gothic3ds.cia for the HOME menu (needs makerom + bannertool, see scripts/make_cia.sh)
cia: all
	@scripts/make_cia.sh $(CURDIR)/$(TARGET).cia

clean:
	@echo clean ...
	@rm -fr $(BUILD) $(TARGET).3dsx $(TARGET).smdh $(TARGET).elf

#---------------------------------------------------------------------------------
else
#---------------------------------------------------------------------------------

DEPENDS := $(OFILES:.o=.d)

$(OUTPUT).3dsx: $(OUTPUT).elf $(OUTPUT).smdh

$(OUTPUT).elf: $(OFILES)

ifneq ($(strip $(OG_OBJS)),)
# Bullet's default 16-part limit forces the whole landscape into an
# uncompressed BVH. Use the same part ID layout for packing and traversal.
# btQuantizedBvh.cpp includes its sibling by basename, bypassing -I.
$(filter %/btQuantizedBvh.o,$(OG_OBJS)): OG_CPPFLAGS += -include $(OG_SRC)/$(OG_BVH)
$(filter %/btQuantizedBvh.o %/btOptimizedBvh.o %/btInternalEdgeUtility.o %/physicvbo.o,$(OG_OBJS)): $(OG_SRC)/$(OG_BVH)
# Upstream OpenGothic/ZenKit/Bullet/DirectMusic and port/opengothic need
# C++20 with exceptions and RTTI and path-preserving object names (upstream
# has duplicate basenames across subdirectories).
$(OG_BUILD)/%.o: $(TOPDIR)/%.cpp
	@mkdir -p $(dir $@)
	$(SILENTMSG) $(notdir $<)
	$(SILENTCMD)$(CXX) -MMD -MP -MF $(@:.o=.d) $(OG_CPPFLAGS) $(OG_INCLUDES) $(OG_CXXFLAGS) -c $< -o $@
$(OG_BUILD)/%.o: $(TOPDIR)/%.cc
	@mkdir -p $(dir $@)
	$(SILENTMSG) $(notdir $<)
	$(SILENTCMD)$(CXX) -MMD -MP -MF $(@:.o=.d) $(OG_CPPFLAGS) $(OG_INCLUDES) $(OG_CXXFLAGS) -c $< -o $@
$(OG_BUILD)/%.o: $(TOPDIR)/%.c
	@mkdir -p $(dir $@)
	$(SILENTMSG) $(notdir $<)
	$(SILENTCMD)$(CC) -MMD -MP -MF $(@:.o=.d) $(OG_CPPFLAGS) $(OG_C_INCLUDES) $(OG_CFLAGS) -c $< -o $@
endif

-include $(DEPENDS)

#---------------------------------------------------------------------------------
endif
#---------------------------------------------------------------------------------
