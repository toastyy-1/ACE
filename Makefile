CXX      := g++
CC       := gcc
CPPFLAGS := -Isrc -Ithird_party -D_USE_MATH_DEFINES
# keep -ffp-contract=off and never add -ffast-math, both change sim results
OPT      := -O3 -ffp-contract=off
CXXFLAGS := -std=c++20 -Wall -Wpedantic -pthread $(OPT)
CFLAGS   := -std=c11 -Wall -Wpedantic $(OPT)
DEPFLAGS  = -MMD -MP

# setup, a folder in config/ (`make run SETUP=my_setup`)
SETUP ?= example

# `make V=1` prints the full commands
Q := $(if $(V),,@)

# ---------------------------------------------------------------------------
# platform
# ---------------------------------------------------------------------------
ifeq ($(OS),Windows_NT)
    EXE          := .exe
    JOBS         := $(NUMBER_OF_PROCESSORS)
    LDLIBS       := -lraylib -lopengl32 -lgdi32 -lwinmm -latomic
    BGFX_SYSLIBS := -lglfw3 -lopengl32 -lgdi32 -luser32 -lshell32 -lkernel32 -lwinmm -latomic
    CMAKE_GEN    := MinGW Makefiles
    UNZIP        := tar -xf
    UNZIP_DEST   := -C
    # cmd.exe echoes the quotes back, sh doesn't
    CMD_SHELL    := $(findstring ",$(shell echo "x"))
else
    JOBS       := $(shell nproc 2>/dev/null || sysctl -n hw.ncpu)
    CMAKE_GEN  := Unix Makefiles
    UNZIP      := unzip -o
    UNZIP_DEST := -d
    ifeq ($(shell uname -s),Darwin)
        FC_LIB_LDFLAGS := -undefined dynamic_lookup
        LDLIBS         := -lraylib -framework OpenGL -framework Cocoa -framework IOKit -framework CoreVideo
        BGFX_SYSLIBS   := -lglfw -framework OpenGL -framework Cocoa -framework IOKit -framework CoreVideo -framework Metal -framework QuartzCore
    else
        LDLIBS       := -lraylib -lGL -lm -lpthread -ldl -lrt -lX11 -latomic
        # fc libraries call back into fc_active_stage and fc_debug_*, export only those so nothing else gets interposed
        FC_LDFLAGS   := -Wl,--export-dynamic-symbol=fc_active_stage -Wl,--export-dynamic-symbol='fc_debug_*' -ldl
        BGFX_SYSLIBS := -lglfw -lGL -lm -lpthread -ldl -lrt -lX11 -latomic
    endif
endif

ifneq ($(CMD_SHELL),)
    winpath = $(subst /,\,$1)
    MKDIR   = mkdir "$(call winpath,$1)" 2>nul || ver >nul
    RM      = del /Q $(call winpath,$1) 2>nul || ver >nul
    RMDIR   = rmdir /S /Q $(call winpath,$1) 2>nul || ver >nul
else
    MKDIR = mkdir -p $1
    RM    = rm -f $1
    RMDIR = rm -rf $1
endif

# use every core unless -j is given, clean and bgfx-deps have to finish before any other goal starts
ifeq ($(filter clean bgfx-deps,$(MAKECMDGOALS))$(filter -j% --jobserver%,$(MAKEFLAGS)),)
    MAKEFLAGS += -j$(JOBS)
endif

.DEFAULT_GOAL := all
.DELETE_ON_ERROR:
.PHONY: all controllers nesc run bgfx run-bgfx headless run-headless shaders-bgfx bgfx-deps clean

# ---------------------------------------------------------------------------
# sources
# ---------------------------------------------------------------------------
SIM_SRCS      := $(wildcard src/sim/src/*.cpp) src/flight-controller-api/fc_api.cpp
RENDERER_SRCS := $(wildcard src/renderer/*.cpp)
RAYLIB_SRCS   := $(wildcard src/renderer/raylib/*.cpp)
BGFX_SRCS     := $(wildcard src/renderer/bgfx/*.cpp)

# raylib and headless share the native objects, only main.cpp differs
OBJ           := build/obj
objs           = $(patsubst src/%,$(OBJ)/$1/%.o,$2)
RAYLIB_OBJS   := $(call objs,native,src/main.cpp $(SIM_SRCS) $(RENDERER_SRCS) $(RAYLIB_SRCS))
HEADLESS_OBJS := $(call objs,headless,src/main.cpp) $(call objs,native,$(SIM_SRCS))
BGFX_OBJS     := $(call objs,bgfx,src/main.cpp $(SIM_SRCS) $(RENDERER_SRCS) $(BGFX_SRCS))

TARGET          := program$(EXE)
BGFX_TARGET     := program-bgfx$(EXE)
HEADLESS_TARGET := program-headless$(EXE)

# ---------------------------------------------------------------------------
# compiling
# ---------------------------------------------------------------------------
BGFX_DIR := build/bgfx
BGFX_SUB := third_party/bgfx.cmake

$(OBJ)/native/%:   VARIANT := -march=native
$(OBJ)/headless/%: VARIANT := -march=native -DHEADLESS
# bgfx/3rdparty provides stb/stb_truetype.h for the Greek glyph atlas
$(OBJ)/bgfx/%:     VARIANT := -mtune=native -DUSE_BGFX -DBX_CONFIG_DEBUG=0 \
                              -I$(BGFX_SUB)/bgfx/include -I$(BGFX_SUB)/bx/include -I$(BGFX_SUB)/bimg/include \
                              -I$(BGFX_SUB)/bgfx/3rdparty

define COMPILE_RULE
$(OBJ)/$1/%.o: src/% Makefile
	@$$(call MKDIR,$$(@D))
	@echo CXX $$<
	$$(Q)$$(CXX) $$(CPPFLAGS) $$(CXXFLAGS) $$(VARIANT) $$(DEPFLAGS) -c $$< -o $$@
endef
$(foreach v,native headless bgfx,$(eval $(call COMPILE_RULE,$v)))

-include $(patsubst %.o,%.d,$(sort $(RAYLIB_OBJS) $(HEADLESS_OBJS) $(BGFX_OBJS)))

# ---------------------------------------------------------------------------
# programs
# ---------------------------------------------------------------------------
# JPL DE440 ephemeris for sun and moon gravity, covers 1849 - 2150
EPHEMERIS := config/de440s.bsp

all: $(TARGET) controllers

$(TARGET): $(RAYLIB_OBJS) | $(EPHEMERIS)
	@echo LINK $@
	$(Q)$(CXX) $(CXXFLAGS) $(RAYLIB_OBJS) -o $@ $(LDLIBS) $(FC_LDFLAGS)

run: $(TARGET) controllers
	./$(TARGET) $(SETUP)

headless: $(HEADLESS_TARGET)

$(HEADLESS_TARGET): $(HEADLESS_OBJS) | $(EPHEMERIS)
	@echo LINK $@
	$(Q)$(CXX) $(CXXFLAGS) $(HEADLESS_OBJS) -o $@ $(FC_LDFLAGS)

run-headless: headless controllers
	./$(HEADLESS_TARGET) $(SETUP)

$(EPHEMERIS):
	curl -fL -o $@ https://naif.jpl.nasa.gov/pub/naif/generic_kernels/spk/planets/de440s.bsp

# ---------------------------------------------------------------------------
# flight controllers, every folder in the setup's controllers/ is built into
# build/controllers/<setup>/<folder>.so
# ---------------------------------------------------------------------------
rwildcard = $(foreach d,$(wildcard $(1:=/*)),$(call rwildcard,$d,$2) $(filter $(subst *,%,$2),$d))

FC_DIR   := config/$(SETUP)/controllers
FC_BUILD := build/controllers/$(SETUP)
FC_NAMES := $(notdir $(patsubst %/,%,$(wildcard $(FC_DIR)/*/)))
FC_LIBS  := $(FC_NAMES:%=$(FC_BUILD)/%.so)

define FC_RULES
$1_OBJS := $$(patsubst $(FC_DIR)/%,$(FC_BUILD)/%.o,$$(call rwildcard,$(FC_DIR)/$1,*.c *.cpp))

$(FC_BUILD)/$1.so: $$($1_OBJS)
	@echo LINK $$@
	$$(Q)$$(CXX) $$(CXXFLAGS) -shared $$(FC_LIB_LDFLAGS) $$^ -o $$@

$(FC_BUILD)/$1/%.c.o: $(FC_DIR)/$1/%.c Makefile
	@$$(call MKDIR,$$(@D))
	@echo CC $$<
	$$(Q)$$(CC) $$(CPPFLAGS) $$(CFLAGS) -fPIC $$(DEPFLAGS) -I$(FC_DIR)/$1 -c $$< -o $$@

$(FC_BUILD)/$1/%.cpp.o: $(FC_DIR)/$1/%.cpp Makefile
	@$$(call MKDIR,$$(@D))
	@echo CXX $$<
	$$(Q)$$(CXX) $$(CPPFLAGS) $$(CXXFLAGS) -fPIC $$(DEPFLAGS) -I$(FC_DIR)/$1 -c $$< -o $$@

-include $$($1_OBJS:.o=.d)
endef
$(foreach n,$(FC_NAMES),$(eval $(call FC_RULES,$n)))

controllers: $(FC_LIBS)

# scripted controller for the NESC cases
NESC_FC := build/nesc/schedule_fc.so
nesc: headless $(NESC_FC)

$(NESC_FC): test/nesc/schedule_fc.cpp Makefile
	@$(call MKDIR,$(@D))
	@echo CXX $<
	$(Q)$(CXX) $(CPPFLAGS) $(CXXFLAGS) -fPIC $(DEPFLAGS) -MF $(@:.so=.d) -MT $@ -shared $(FC_LIB_LDFLAGS) $< -o $@

-include $(NESC_FC:.so=.d)

# ---------------------------------------------------------------------------
# bgfx
# ---------------------------------------------------------------------------
BGFX_LIBS := $(addprefix $(BGFX_DIR)/cmake/,bgfx/libbgfx.a bimg/libbimg_decode.a bimg/libbimg.a bx/libbx.a)
SHADERC   := $(BGFX_DIR)/cmake/bgfx/shaderc$(EXE)
ASSET_DIR := src/renderer/bgfx
TEX_ZIP   := $(ASSET_DIR)/bgfx.textures.zip
BGFX_TEXTURES_READY := $(ASSET_DIR)/.bgfx_textures_ready

SHADER_DIR  := $(ASSET_DIR)/shaders
SHADER_BINS := $(patsubst %.sc,%.bin,$(wildcard $(SHADER_DIR)/vs_*.sc $(SHADER_DIR)/fs_*.sc))
$(SHADER_DIR)/vs_%.bin: SHADER_TYPE := vertex
$(SHADER_DIR)/fs_%.bin: SHADER_TYPE := fragment

bgfx: $(BGFX_TARGET) shaders-bgfx

$(BGFX_TARGET): $(BGFX_OBJS) $(wildcard $(BGFX_LIBS)) | $(EPHEMERIS)
	@echo LINK $@
	$(Q)$(CXX) $(CXXFLAGS) $(BGFX_OBJS) -o $@ $(BGFX_LIBS) $(BGFX_SYSLIBS) $(FC_LDFLAGS)

run-bgfx: bgfx controllers
	./$(BGFX_TARGET) $(SETUP)

# loaded at runtime, so they don't relink the program
shaders-bgfx: $(SHADER_BINS)

$(SHADER_BINS): %.bin: %.sc $(SHADER_DIR)/varying.def.sc
	@echo SHADER $<
	$(Q)$(SHADERC) -f $< -o $@ --type $(SHADER_TYPE) --platform linux -p 150 -i $(BGFX_SUB)/bgfx/src --varyingdef $(SHADER_DIR)/varying.def.sc

$(BGFX_TEXTURES_READY): $(TEX_ZIP)
	git lfs pull --include "$(TEX_ZIP)"
	$(UNZIP) $(TEX_ZIP) $(UNZIP_DEST) $(ASSET_DIR)
	touch $@

bgfx-deps: $(BGFX_TEXTURES_READY)
	git submodule update --init --recursive
	cmake -S $(BGFX_SUB) -B $(BGFX_DIR) -G "$(CMAKE_GEN)" \
	    -DCMAKE_BUILD_TYPE=Release -DBGFX_BUILD_EXAMPLES=OFF -DBGFX_BUILD_TOOLS=ON
	cmake --build $(BGFX_DIR) -j $(JOBS)

# keeps the bgfx libraries and textures, they take the longest to build
clean:
	$(call RM,$(TARGET) $(BGFX_TARGET) $(HEADLESS_TARGET))
	$(call RMDIR,$(OBJ) build/controllers build/nesc)
