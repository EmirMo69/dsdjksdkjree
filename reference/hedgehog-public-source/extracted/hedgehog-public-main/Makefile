# HedgeHog engine: inference + community search + OGXM match format
#
# Targets:
#   make              build the example program and smoke tests
#   make example      build examples/eval_position
#   make tests        build the smoke tests
#   make run-tests    build and run the smoke tests
#   make ogxm         build the OGXM round-trip example, the two CLIs + libogxm.so
#   make ogxm-example build only examples/ogxm_roundtrip
#   make ogxm-tools   build the CLIs: ogxm_convert (binary <-> JSON) and
#                     ogxm_stream (count, verify, split, to-jsonl over .ogxms)
#   make libogxm      build the shared library for Python ctypes (libogxm.so)
#   make libogxf      build the C ABI inference library (libogxf.a/.so/.dylib)
#                     plus its C99 example (see docs/CAPI_LIBRARY.md)
#   make clean        remove build artifacts
#
#   NATIVE=0          build without -march=native (portable binaries, and the
#                     fix for toolchains whose assembler rejects what
#                     -march=native selects)
#
# For the browser/WASM build of the OGXM library, see wasm/Makefile.wasm.

CXX      ?= g++
CC       ?= gcc

# -march=native is worth a lot here and is on by default. Some toolchains,
# GCC in a VM or a container especially, detect CPU features their assembler
# then refuses; the build dies on an instruction rather than on anything in
# this source tree. Build with NATIVE=0 if you see that, or to produce binaries
# for a machine other than this one.
NATIVE   ?= 1
ifeq ($(NATIVE),0)
ARCHFLAGS =
else
ARCHFLAGS = -march=native
endif

INCLUDES  = -I. -Isrc -Ilib -Ihwy
CXXFLAGS  = -O3 -Wall -Wextra -std=c++17 $(ARCHFLAGS) $(INCLUDES)
CFLAGS    = -O3 -Wall -Wextra $(ARCHFLAGS) $(INCLUDES)
LDLIBS    = -lm -lpthread

OBJ_DIR   = obj
BUILD_DIR = build

# Where Make should look for sources when a pattern rule fires.
VPATH = src:src/capi:src/nn:src/nn/experts:src/cube:src/endgame:src/match:hwy/hwy:lib/unity

# Shared-library naming and linking differ per platform. macOS ships libc++ as a
# system library, so nothing needs folding in there; elsewhere the C++ runtime
# goes into libogxf itself, which is what lets a C program link it and need no
# C++ toolchain of its own.
UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Darwin)
SHLIB_EXT          = .dylib
OGXF_SHLIB_LDFLAGS = -dynamiclib -install_name @rpath/libogxf.dylib
OGXF_RPATH         = -Wl,-rpath,@loader_path
else
SHLIB_EXT          = .so
OGXF_SHLIB_LDFLAGS = -shared -static-libstdc++ -static-libgcc
OGXF_RPATH         = -Wl,-rpath,'$$ORIGIN'
endif

# Highway SIMD runtime (vendored)
HWY_OBJS = $(OBJ_DIR)/hwy_targets.o $(OBJ_DIR)/hwy_abort.o

# Expert feature implementations. Every id a model may reference in an EXPR or
# ENSR chunk resolves through these; a model naming an id this build has no
# implementation for is refused at load time, not silently zero-filled.
EXPERT_NAMES = \
    expert_anchor_count expert_anchor_position expert_attack_contain \
    expert_bar_count expert_blot_count expert_borne_off expert_builders \
    expert_contact expert_has_advanced_anchor expert_has_low_anchor \
    expert_home_board expert_max_pip_dist expert_pip_count \
    expert_prime_length expert_race_leader expert_timing expert_trapped \
    expert_primitives shot_tables
EXPERT_OBJS = $(addprefix $(OBJ_DIR)/,$(addsuffix .o,$(EXPERT_NAMES)))

# Core engine
ENGINE_OBJS = \
    $(OBJ_DIR)/backgammon.o \
    $(OBJ_DIR)/ogid.o \
    $(OBJ_DIR)/nn_eval.o \
    $(OBJ_DIR)/nn_features.o \
    $(OBJ_DIR)/nn_extract_1hot_simd.o \
    $(OBJ_DIR)/nn_io.o \
    $(OBJ_DIR)/nn_quant.o \
    $(OBJ_DIR)/dense_chain.o \
    $(OBJ_DIR)/nn_expert.o \
    $(OBJ_DIR)/nn_expert_registry.o \
    $(EXPERT_OBJS) \
    $(OBJ_DIR)/cube_decision.o \
    $(OBJ_DIR)/cubeful_equity.o \
    $(OBJ_DIR)/endgame_stub.o

ALL_OBJS = $(HWY_OBJS) $(ENGINE_OBJS)

# OGXM match format read/write library. Its only dependencies are the
# public backgammon + ogid cores, the header-only cube and MET helpers, and the
# vendored json.hpp / picosha2.h. It writes and reads v2, and still reads v1
# through the frozen v1 reader (ogxm_v1_read, ogxm_v1_json, ogxm2_v1).
OGXM_NAMES = \
    ogxm_io ogxm_v1_read ogxm_replay \
    ogxm_json ogxm_json_util ogxm_v1_json ogxm2_json ogxm2_view ogxm2_v1 \
    ogxm2_io ogxm2_validate ogxm2_level ogxm2_timing ogxm2_replay ogxm2_score ogxm2_stream
OGXM_OBJS = $(addprefix $(OBJ_DIR)/,$(addsuffix .o,$(OGXM_NAMES)))
OGXM_BASE_OBJS = $(HWY_OBJS) $(OBJ_DIR)/backgammon.o $(OBJ_DIR)/ogid.o $(OGXM_OBJS)

.PHONY: all example tests clean run-tests ogxm ogxm-example ogxm-tools libogxm libogxf

all: example tests

example: $(BUILD_DIR)/eval_position

tests: $(BUILD_DIR)/test_backgammon_unity $(BUILD_DIR)/test_expert_registry

run-tests: tests
	$(BUILD_DIR)/test_backgammon_unity
	$(BUILD_DIR)/test_expert_registry

ogxm: ogxm-example ogxm-tools libogxm

ogxm-example: $(BUILD_DIR)/ogxm_roundtrip

ogxm-tools: $(BUILD_DIR)/ogxm_convert $(BUILD_DIR)/ogxm_stream

libogxm: $(BUILD_DIR)/libogxm.so

libogxf: $(BUILD_DIR)/libogxf.a $(BUILD_DIR)/libogxf$(SHLIB_EXT) $(BUILD_DIR)/ogxf_eval_c

$(OBJ_DIR) $(BUILD_DIR):
	@mkdir -p $@

# ---- Pattern rules (VPATH supplies the directory) ----

# The cube sources are C that is compiled as C++, as upstream does: they reach
# eval/equity.h, whose layout guard is a C++ static_assert.
CUBE_C_NAMES = cube_decision cubeful_equity

$(addprefix $(OBJ_DIR)/,$(addsuffix .o,$(CUBE_C_NAMES))): $(OBJ_DIR)/%.o: %.c | $(OBJ_DIR)
	$(CXX) $(CXXFLAGS) -x c++ -Wno-deprecated -c $< -o $@

$(OBJ_DIR)/%.o: %.cpp | $(OBJ_DIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OBJ_DIR)/%.o: %.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

# Position-independent variants for the shared library.
$(OBJ_DIR)/%_pic.o: %.cpp | $(OBJ_DIR)
	$(CXX) $(CXXFLAGS) -fPIC -c $< -o $@

$(OBJ_DIR)/%_pic.o: %.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -fPIC -c $< -o $@

# Highway vendored sources have a deeper path; explicit rules instead of VPATH.
$(OBJ_DIR)/hwy_targets.o: hwy/hwy/targets.cc | $(OBJ_DIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OBJ_DIR)/hwy_abort.o: hwy/hwy/abort.cc | $(OBJ_DIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OBJ_DIR)/hwy_targets_pic.o: hwy/hwy/targets.cc | $(OBJ_DIR)
	$(CXX) $(CXXFLAGS) -fPIC -c $< -o $@

$(OBJ_DIR)/hwy_abort_pic.o: hwy/hwy/abort.cc | $(OBJ_DIR)
	$(CXX) $(CXXFLAGS) -fPIC -c $< -o $@

# ---- Executables ----

$(BUILD_DIR)/eval_position: examples/eval_position.cpp $(ALL_OBJS) | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -o $@ $< $(ALL_OBJS) $(LDLIBS)

$(BUILD_DIR)/test_backgammon_unity: tests/test_backgammon_unity.cpp $(HWY_OBJS) $(OBJ_DIR)/backgammon.o $(OBJ_DIR)/unity.o | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDLIBS)

REGISTRY_TEST_OBJS = $(HWY_OBJS) $(OBJ_DIR)/backgammon.o $(OBJ_DIR)/nn_expert_registry.o \
                     $(EXPERT_OBJS) $(OBJ_DIR)/unity.o

$(BUILD_DIR)/test_expert_registry: tests/test_expert_registry.cpp $(REGISTRY_TEST_OBJS) | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -o $@ $< $(REGISTRY_TEST_OBJS) $(LDLIBS)

$(BUILD_DIR)/ogxm_roundtrip: examples/ogxm_roundtrip.cpp $(OGXM_BASE_OBJS) | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -o $@ $< $(OGXM_BASE_OBJS) $(LDLIBS)

$(BUILD_DIR)/ogxm_convert $(BUILD_DIR)/ogxm_stream: $(BUILD_DIR)/%: tools/%.cpp $(OGXM_BASE_OBJS) | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -o $@ $< $(OGXM_BASE_OBJS) $(LDLIBS)

# ---- libogxf: C ABI inference library (src/capi/ogxf.h) ----
#
# Load a model, evaluate a position, five probabilities out, callable from C99
# and from anything with a C FFI. src/capi/ogxf_capi.cpp holds no evaluation
# logic: it links this same engine and contributes only argument checking, board
# conversion and error mapping, so there is no second implementation of the
# format to drift from this one.
#
# It gets its own object tree rather than reusing the _pic.o rules above,
# because these objects are built -fvisibility=hidden so the shared library
# exports only the ogxf_* entry points. libogxm.so needs exactly the opposite:
# ctypes binds its symbols by name.
OGXF_OBJ_DIR  = $(OBJ_DIR)/ogxf
OGXF_CXXFLAGS = $(CXXFLAGS) -fPIC -fvisibility=hidden

OGXF_NAMES = ogxf_capi backgammon ogid nn_eval nn_features \
    nn_extract_1hot_simd nn_io nn_quant dense_chain nn_expert nn_expert_registry \
    $(EXPERT_NAMES)

OGXF_OBJS = $(addprefix $(OGXF_OBJ_DIR)/,$(addsuffix .o,$(OGXF_NAMES))) \
    $(OGXF_OBJ_DIR)/hwy_targets.o $(OGXF_OBJ_DIR)/hwy_abort.o

$(OGXF_OBJ_DIR):
	@mkdir -p $@

$(OGXF_OBJ_DIR)/%.o: %.cpp | $(OGXF_OBJ_DIR)
	$(CXX) $(OGXF_CXXFLAGS) -c $< -o $@

$(OGXF_OBJ_DIR)/hwy_targets.o: hwy/hwy/targets.cc | $(OGXF_OBJ_DIR)
	$(CXX) $(OGXF_CXXFLAGS) -c $< -o $@

$(OGXF_OBJ_DIR)/hwy_abort.o: hwy/hwy/abort.cc | $(OGXF_OBJ_DIR)
	$(CXX) $(OGXF_CXXFLAGS) -c $< -o $@

$(BUILD_DIR)/libogxf.a: $(OGXF_OBJS) | $(BUILD_DIR)
	$(AR) rcs $@ $(OGXF_OBJS)

$(BUILD_DIR)/libogxf$(SHLIB_EXT): $(OGXF_OBJS) | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OGXF_SHLIB_LDFLAGS) -o $@ $(OGXF_OBJS) $(LDLIBS)

# Compiled by the C compiler at -std=c99 -pedantic, deliberately: that is the
# standing check that ogxf.h stays free of C++ and of compiler extensions.
$(BUILD_DIR)/ogxf_eval_c: examples/ogxf_eval.c src/capi/ogxf.h $(BUILD_DIR)/libogxf$(SHLIB_EXT) | $(BUILD_DIR)
	$(CC) -std=c99 -Wall -Wextra -pedantic -O2 -Isrc/capi -o $@ $< \
	    -L$(BUILD_DIR) -logxf $(OGXF_RPATH) -lm

# ---- Shared library (Python ctypes) ----
# Everything PIC: hwy + backgammon + ogid + OGXM core + the ctypes shim.
LIBOGXM_PIC_OBJS = \
    $(OBJ_DIR)/hwy_targets_pic.o \
    $(OBJ_DIR)/hwy_abort_pic.o \
    $(OBJ_DIR)/backgammon_pic.o \
    $(OBJ_DIR)/ogid_pic.o \
    $(addprefix $(OBJ_DIR)/,$(addsuffix _pic.o,$(OGXM_NAMES))) \
    $(OBJ_DIR)/ogxm_bindings_pic.o

$(BUILD_DIR)/libogxm.so: $(LIBOGXM_PIC_OBJS) | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -shared -o $@ $(LIBOGXM_PIC_OBJS) $(LDLIBS)

clean:
	rm -rf $(OBJ_DIR) $(BUILD_DIR)
