CXX := clang++
ARCH_FLAGS := -arch arm64 -mmacosx-version-min=14.0
OPT_FLAGS := -O2 -g -fPIC -fvisibility=hidden -std=gnu++14
DEFINES := -DPOSIX -D_POSIX -DOSX -D_OSX -DPLATFORM_OSX -DPLATFORM_64BITS -DX64BITS -DGNUC -DUSE_SDL -DLEFT4DEAD2 -DVPHYSICS_EXPORTS -DUSE_STDC_FOR_SIMD=1 -DRT_FAST_MEMORY -DNO_MALLOC_OVERRIDE -DNO_HOOK_MALLOC
WARN_FLAGS := -Wall -Wextra -Wno-unused-parameter -Wno-reorder -Wno-invalid-offsetof -Wno-overloaded-virtual -Wno-char-subscripts -Wno-deprecated-declarations -Wno-missing-field-initializers -Wno-macro-redefined -Wno-nontrivial-memcall
INCLUDES := -Isrc/vphysics_havok -Isrc/vphysics_havok/runtime_headers -Isrc/public -Isrc/public/tier0 -Isrc/public/tier1 -Isrc/common

SRCS := \
	src/vphysics_havok/havok_vm.cpp \
	src/vphysics_havok/havok_collision.cpp \
	src/vphysics_havok/havok_object.cpp \
	src/vphysics_havok/havok_environment.cpp \
	src/vphysics_havok/havok_interface.cpp

OBJDIR := build_arm64/vphysics_havok/bridge_obj
BINDIR := build_arm64/bin
GUEST_LIB := build_arm64/vphysics_havok/libhavok_guest.a
OBJS := $(patsubst src/vphysics_havok/%.cpp,$(OBJDIR)/%.o,$(SRCS))

.PHONY: all test clean

all: $(BINDIR)/vphysics_havok.dylib $(BINDIR)/test_vphysics

$(OBJDIR)/%.o: src/vphysics_havok/%.cpp src/vphysics_havok/havok_vm.h
	@mkdir -p $(dir $@)
	$(CXX) $(ARCH_FLAGS) $(OPT_FLAGS) $(DEFINES) $(WARN_FLAGS) $(INCLUDES) -c $< -o $@

$(BINDIR)/vphysics_havok.dylib: $(OBJS) $(GUEST_LIB)
	@mkdir -p $(dir $@)
	$(CXX) $(ARCH_FLAGS) -dynamiclib -install_name @loader_path/vphysics.dylib $(OBJS) -Wl,-force_load,$(GUEST_LIB) -liconv -lpthread -o $@
	codesign --force --sign - $@

$(BINDIR)/test_vphysics: src/vphysics_havok/test_vphysics.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(ARCH_FLAGS) -O2 -g -std=gnu++14 $(DEFINES) $(WARN_FLAGS) $(INCLUDES) $< -o $@
	codesign --force --sign - $@

test: all
	./$(BINDIR)/test_vphysics ./$(BINDIR)/vphysics_havok.dylib

clean:
	rm -rf $(OBJDIR) $(BINDIR)/vphysics_havok.dylib $(BINDIR)/test_vphysics
