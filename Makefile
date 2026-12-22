CXX      := g++
CC       := gcc
CXXFLAGS := -std=c++20 -Wall -Wpedantic -Isrc -Ithird_party -pthread -O3 -ffp-contract=off -flto -funroll-loops -D_USE_MATH_DEFINES
CFLAGS   := -std=c11 -Wall -Wpedantic -Isrc -O3 -ffp-contract=off

# --- flight controller (swap this out to test your own) ---
# whatever you point FC_SRC at must implement fc_init / fc_update / fc_free from
# src/flight-controller/fc_api.h. .c and .cpp both work, and it can be more than one file:
#
#     make FC_SRC=src/flight-controller/my_fc/my_fc.c
#     make FC_SRC="src/flight-controller/my_fc/my_nav.cpp src/flight-controller/my_fc/my_guidance.cpp"
FC_SRC := src/flight-controller/sub-o-example/src/fc.cpp src/flight-controller/sub-o-example/src/stages.cpp

FC_C_SRCS   := $(filter %.c,$(FC_SRC))
FC_CXX_SRCS := $(filter-out %.c,$(FC_SRC))
FC_C_OBJS   := $(addprefix build/flight-controller/,$(FC_C_SRCS:.c=.o))

# --- per rocket flight controllers ---
# builds FC_SRC into a shared library that a rocket picks with `fc: <path>` in rocket.yaml:
#
#     make fc-lib FC_SRC=src/flight-controller/my_fc/my_fc.c FC_LIB=build/flight-controller/my_fc.so
FC_LIB      := build/flight-controller/sub-o-example.so
FC_PIC_OBJS := $(addprefix build/flight-controller/pic/,$(FC_C_SRCS:.c=.o))

# the library rocket.yaml loads, built by the run targets
EXAMPLE_LIB := build/flight-controller/sub-o-example.so
EXAMPLE_SRC := $(wildcard src/flight-controller/sub-o-example/src/*.cpp)

SIM_SRCS    := src/main.cpp \
               src/sim/src/sim.cpp src/sim/src/rocket.cpp src/sim/src/control.cpp src/sim/src/drag.cpp src/sim/src/propulsion.cpp src/sim/src/gravitation.cpp src/sim/src/atmosphere.cpp src/sim/src/ephemeris.cpp src/sim/src/dop853.cpp \
               src/sim/src/config.cpp src/sim/src/data_export.cpp src/flight-controller/fc_api.cpp \
               $(FC_CXX_SRCS)

COMMON_SRCS := $(SIM_SRCS) $(wildcard src/renderer/*.cpp)

# Every header under src/. The programs are built in one step from their .cpp
# files, so without these as prerequisites a header-only edit (theme colours,
# constants, ...) would leave `make` thinking the program is up to date.
rwildcard = $(foreach d,$(wildcard $(1:=/*)),$(call rwildcard,$d,$2) $(filter $(subst *,%,$2),$d))
HEADERS   := $(call rwildcard,src,*.hpp *.h)

# a plain c controller gets compiled on its own and linked in
build/flight-controller/%.o: %.c src/flight-controller/fc_api.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

build/flight-controller/pic/%.o: %.c src/flight-controller/fc_api.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -fPIC -c $< -o $@

$(EXAMPLE_LIB): $(EXAMPLE_SRC) $(HEADERS)
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -fPIC -shared $(FC_LIB_LDFLAGS) $(EXAMPLE_SRC) -o $@

fc-lib: $(FC_PIC_OBJS)
	@mkdir -p $(dir $(FC_LIB))
	$(CXX) $(CXXFLAGS) -fPIC -shared $(FC_LIB_LDFLAGS) $(FC_CXX_SRCS) $(FC_PIC_OBJS) -o $(FC_LIB)

# --- raylib backend (`make`): wireframe, no textures, no bgfx needed ---
RAYLIB_SRCS := $(wildcard src/renderer/raylib/*.cpp)
RAYLIB_ARCH := -march=native
TARGET      := program

# JPL DE440 ephemeris for sun and moon gravity
EPHEMERIS   := config/de440s.bsp

# --- bgfx backend (`make bgfx`) ---
BGFX_SRCS   := $(wildcard src/renderer/bgfx/*.cpp)
BGFX_ARCH   := -mtune=native
BGFX_TARGET := program-bgfx
BGFX_DIR    := build/bgfx
BGFX_SUB    := third_party/bgfx.cmake
SHADER_DIR  := src/renderer/bgfx/shaders
ASSET_DIR   := src/renderer/bgfx
TEX_ZIP     := $(ASSET_DIR)/bgfx.textures.zip
BGFX_TEXTURES_READY := $(ASSET_DIR)/.bgfx_textures_ready
BGFX_DEFS   := -DUSE_BGFX -D_USE_MATH_DEFINES -DBX_CONFIG_DEBUG=0
# bgfx/3rdparty provides stb/stb_truetype.h for the Greek glyph atlas.
BGFX_INCS   := -I$(BGFX_SUB)/bgfx/include -I$(BGFX_SUB)/bx/include -I$(BGFX_SUB)/bimg/include \
               -I$(BGFX_SUB)/bgfx/3rdparty
BGFX_LIBS   := $(BGFX_DIR)/cmake/bgfx/libbgfx.a \
               $(BGFX_DIR)/cmake/bimg/libbimg_decode.a \
               $(BGFX_DIR)/cmake/bimg/libbimg.a \
               $(BGFX_DIR)/cmake/bx/libbx.a

# --- headless (`make headless`): no renderer ---
HEADLESS_DEFS   := -DHEADLESS
HEADLESS_TARGET := program-headless

ifeq ($(OS),Windows_NT)
    LDLIBS       := -lraylib -lopengl32 -lgdi32 -lwinmm -latomic
    TARGET       := program.exe
    BGFX_TARGET  := program-bgfx.exe
    HEADLESS_TARGET := program-headless.exe
    BGFX_SYSLIBS := -lglfw3 -lopengl32 -lgdi32 -luser32 -lshell32 -lkernel32 -lwinmm -latomic
    SHADERC      := $(BGFX_DIR)/cmake/bgfx/shaderc.exe
    CMAKE_GEN    := MinGW Makefiles
    RM           := del /Q
    UNZIP        := tar -xf
    UNZIP_DEST   := -C
else
    UNAME_S := $(shell uname -s)
    ifeq ($(UNAME_S),Darwin)
        FC_LIB_LDFLAGS := -undefined dynamic_lookup
        LDLIBS       := -lraylib -framework OpenGL -framework Cocoa -framework IOKit -framework CoreVideo
        BGFX_SYSLIBS := -lglfw -framework OpenGL -framework Cocoa -framework IOKit -framework CoreVideo -framework Metal -framework QuartzCore
    else
        LDLIBS       := -lraylib -lGL -lm -lpthread -ldl -lrt -lX11 -latomic
        # fc libraries call back into fc_active_stage and fc_debug_*, export only those so nothing else gets interposed
        FC_LDFLAGS   := -Wl,--export-dynamic-symbol=fc_active_stage -Wl,--export-dynamic-symbol='fc_debug_*' -ldl
        BGFX_SYSLIBS := -lglfw -lGL -lm -lpthread -ldl -lrt -lX11 -latomic
    endif
    SHADERC   := $(BGFX_DIR)/cmake/bgfx/shaderc
    CMAKE_GEN := Unix Makefiles
    RM        := rm -f
    UNZIP     := unzip -o
    UNZIP_DEST := -d
endif

# ---------------------------------------------------------------------------
# raylib (default)
# ---------------------------------------------------------------------------
$(TARGET): $(COMMON_SRCS) $(RAYLIB_SRCS) $(FC_C_OBJS) $(HEADERS) | $(EPHEMERIS)
	$(CXX) $(CXXFLAGS) $(RAYLIB_ARCH) $(COMMON_SRCS) $(RAYLIB_SRCS) $(FC_C_OBJS) -o $@ $(LDLIBS) $(FC_LDFLAGS)

run: $(TARGET) $(EXAMPLE_LIB)
	./$(TARGET)

# ---------------------------------------------------------------------------
# bgfx
# ---------------------------------------------------------------------------
SHADER_SRCS := $(wildcard $(SHADER_DIR)/vs_*.sc) $(wildcard $(SHADER_DIR)/fs_*.sc)
SHADER_BINS := $(SHADER_SRCS:.sc=.bin)

bgfx: $(BGFX_TARGET)

$(BGFX_TARGET): $(COMMON_SRCS) $(BGFX_SRCS) $(FC_C_OBJS) $(HEADERS) shaders-bgfx | $(EPHEMERIS)
	$(CXX) $(CXXFLAGS) $(BGFX_ARCH) $(BGFX_DEFS) $(BGFX_INCS) \
	    $(COMMON_SRCS) $(BGFX_SRCS) $(FC_C_OBJS) -o $@ $(BGFX_LIBS) $(BGFX_SYSLIBS) $(FC_LDFLAGS)

run-bgfx: bgfx $(EXAMPLE_LIB)
	./$(BGFX_TARGET)

# ---------------------------------------------------------------------------
# headless
# ---------------------------------------------------------------------------
headless: $(HEADLESS_TARGET)

$(HEADLESS_TARGET): $(SIM_SRCS) $(FC_C_OBJS) $(HEADERS) | $(EPHEMERIS)
	$(CXX) $(CXXFLAGS) $(RAYLIB_ARCH) $(HEADLESS_DEFS) $(SIM_SRCS) $(FC_C_OBJS) -o $@ $(FC_LDFLAGS)

run-headless: headless $(EXAMPLE_LIB)
	./$(HEADLESS_TARGET)

shaders-bgfx: $(SHADER_BINS)

$(SHADER_DIR)/vs_%.bin: $(SHADER_DIR)/vs_%.sc $(SHADER_DIR)/varying.def.sc
	$(SHADERC) -f $< -o $@ --type vertex   --platform linux -p 150 -i $(BGFX_SUB)/bgfx/src --varyingdef $(SHADER_DIR)/varying.def.sc

$(SHADER_DIR)/fs_%.bin: $(SHADER_DIR)/fs_%.sc $(SHADER_DIR)/varying.def.sc
	$(SHADERC) -f $< -o $@ --type fragment --platform linux -p 150 -i $(BGFX_SUB)/bgfx/src --varyingdef $(SHADER_DIR)/varying.def.sc

$(BGFX_TEXTURES_READY): $(TEX_ZIP)
	git lfs pull --include "$(TEX_ZIP)"
	$(UNZIP) $(TEX_ZIP) $(UNZIP_DEST) $(ASSET_DIR)
	touch $@

bgfx-deps: $(BGFX_TEXTURES_READY)
	git submodule update --init --recursive
	cmake -S $(BGFX_SUB) -B $(BGFX_DIR) -G "$(CMAKE_GEN)" \
	    -DCMAKE_BUILD_TYPE=Release -DBGFX_BUILD_EXAMPLES=OFF -DBGFX_BUILD_TOOLS=ON
	cmake --build $(BGFX_DIR) -j 12

# ---------------------------------------------------------------------------
# JPL DE440 ephemeris, covers 1849 - 2150
# ---------------------------------------------------------------------------
$(EPHEMERIS):
	curl -fL -o $@ https://naif.jpl.nasa.gov/pub/naif/generic_kernels/spk/planets/de440s.bsp

clean:
	$(RM) $(TARGET) $(BGFX_TARGET) $(HEADLESS_TARGET)
	$(RM) $(FC_C_OBJS) $(FC_PIC_OBJS)

.PHONY: fc-lib run run-bgfx bgfx headless run-headless shaders-bgfx bgfx-deps clean
# plain `make` builds the program and its flight controller
all: $(TARGET) $(EXAMPLE_LIB)
.DEFAULT_GOAL := all
.PHONY: all
