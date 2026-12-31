# Builds the recording player from the runtime's graphics files, with no game.
#   make VULKAN_SDK=<folder>     where the Vulkan and shaderc headers and libraries are,
#                                if they aren't installed system-wide.
#   make METAL=1                 also builds in the Metal backend (macOS), chosen when it
#                                runs with WII_RECOMP_RENDERER=metal.
# The picture's size is chosen when it runs, by WII_RECOMP_SCALE, as in the console.
BUILD ?= $(if $(METAL),build-metal,build)
RUNTIME = ../../runtime
GX_SOURCES = debug gaps guest_memory memory_watch gx_backend gx_copy gx_draw gx_efb gx_encode gx_fifo gx_hash gx_record gx_inspect gx_light gx_shader gx_tev gx_texture gx_transform gx_uber gx_vertex gx_vulkan gx_vulkan_device gx_vulkan_pipeline gx_vulkan_window gx_zones timeline dff hud swing
 card
OPT ?= -O2
CFLAGS = $(OPT) -w -fno-strict-aliasing -fwrapv -fsigned-char -ffp-contract=off -I$(RUNTIME) -I/usr/local/include -DGX_WITH_VULKAN
LDLIBS = -L/usr/local/lib -lglfw -lz -lm -lpthread
ifeq ($(shell uname),Darwin)
BREW ?= $(shell brew --prefix 2>/dev/null)
ifneq ($(BREW),)
CFLAGS += -I$(BREW)/include
LDLIBS += -L$(BREW)/lib
endif
endif
ifneq ($(METAL),)
CFLAGS += -DGX_WITH_METAL
METAL_OBJECTS = $(BUILD)/gx_metal.o $(BUILD)/gx_metal_shader.o
LDLIBS += -framework Metal -framework QuartzCore -framework Cocoa $(foreach n,c msl glsl hlsl cpp reflect util core,-lspirv-cross-$(n)) -lc++
endif
ifneq ($(VULKAN_SDK),)
CFLAGS += -I$(VULKAN_SDK)/include
LDLIBS += -L$(VULKAN_SDK)/lib -Wl,-rpath,$(VULKAN_SDK)/lib
endif
ifeq ($(shell uname),Linux)
LDLIBS += -lvulkan -lshaderc  # Debian's name for it.
else
LDLIBS += -lvulkan -lshaderc_shared
endif

OBJECTS = $(addprefix $(BUILD)/,$(GX_SOURCES:=.o) replay.o stubs.o null_backend.o) $(METAL_OBJECTS)

$(BUILD)/replay: $(OBJECTS)
	clang $(OBJECTS) -o $@ $(LDLIBS)

$(BUILD)/%.o: $(RUNTIME)/%.c | $(BUILD)
	clang $(CFLAGS) -MMD -c $< -o $@

$(BUILD)/%.o: $(RUNTIME)/%.m | $(BUILD)
	clang $(CFLAGS) -fobjc-arc -MMD -c $< -o $@

$(BUILD)/%.o: %.c | $(BUILD)
	clang $(CFLAGS) -MMD -c $< -o $@

$(BUILD):
	mkdir -p $(BUILD)

clean:
	rm -rf $(BUILD)

-include $(OBJECTS:.o=.d)
.PHONY: clean
