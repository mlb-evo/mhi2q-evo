.DEFAULT_GOAL := all
UNAME := $(shell uname)

BUILD_DIR = ../build

RENDERER_COMMON = main.c render.c maneuver.c route_path.c server.c stock_resources.c stock_resource_png.c stock_bitmap.c stock_kdk_geometry.c stock_kdk_crossing.c stock_kdk_offset.c stock_kdk_arrow.c stock_kdk_camera.c stock_exit_curve.c stock_exit_axis.c stock_exit_strip.c stock_exit_road.c stock_exit_road_scene.c stock_exitview.c ../common/navigation/exit_model.c stock_camera_animation.c stock_path_trim.c stock_material.c stock_road_geometry.c stock_route_geometry.c stock_original.c ../common/navigation/scene_decision.c stock_runtime.c stock_runtime_math.c stock_texture.c stock_program.c stock_specular.c lane_panel.c scene/scene.c scene/geometry.c scene/layout.c ../common/async_log.c
VENDOR_SRC = ../../third_party/monocypher/monocypher.c ../../third_party/monocypher/monocypher-ed25519.c
TARGET = $(BUILD_DIR)/maneuver_render
HARNESS = $(BUILD_DIR)/test_harness

ifeq ($(UNAME), Darwin)
  # macOS — GLFW + OpenGL 2.1
  CC = cc
  PLATFORM_SRC = platform_macos.c
  CFLAGS = -O2 -std=c99 -Wall -Wextra -DPLATFORM_MACOS
  LDFLAGS = -L/opt/homebrew/lib -lglfw -framework OpenGL -lm
  INCLUDES = -I/opt/homebrew/include -I../common
  HARNESS_LDFLAGS = -L/opt/homebrew/lib -lglfw -framework Cocoa -framework IOKit
  BUILD_HARNESS = 1
else
  # QNX ARM cross-compile
  CC = /usr/qnx650/host/qnx6/x86/usr/bin/ntoarmv7-gcc
  PLATFORM_SRC = platform_qnx.c ../common/cluster_surface.c
  CFLAGS = -O2 -std=gnu99 -Wall -D__QNX__ -DPLATFORM_QNX
  LDFLAGS = -lEGL -lGLESv2 -lscreen -lsocket -lm
  INCLUDES = -I../common
  BUILD_HARNESS = 0
endif

RENDERER_SRC = $(RENDERER_COMMON) $(PLATFORM_SRC)
HARNESS_SRC = test_harness.c
OBJ_DIR = $(BUILD_DIR)/maneuver-objects
C_OBJECTS = $(addprefix $(OBJ_DIR)/,$(RENDERER_SRC:.c=.o)) $(patsubst ../../third_party/%.c,$(OBJ_DIR)/vendor/%.o,$(VENDOR_SRC))
STOCK_RESOURCES = ../../build/stock-rgi-resources/stock_embedded_resources.h
HEADERS = $(wildcard *.h scene/*.h) $(STOCK_RESOURCES)

$(STOCK_RESOURCES): ../../tools/firmware/embed_stock_renderer_resources.py
	python3 ../../tools/firmware/embed_stock_renderer_resources.py
-include $(C_OBJECTS:.o=.d)

ifeq ($(BUILD_HARNESS), 1)
all: $(TARGET) $(HARNESS)
else
all: $(TARGET)
endif

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(TARGET): $(C_OBJECTS) | $(BUILD_DIR)
	$(CC) $^ -o $@ $(LDFLAGS)

$(OBJ_DIR)/%.o: %.c $(HEADERS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INCLUDES) -MMD -MP -c $< -o $@

$(OBJ_DIR)/vendor/%.o: ../../third_party/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INCLUDES) -MMD -MP -c $< -o $@

$(HARNESS): $(HARNESS_SRC) $(wildcard *.h) | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(INCLUDES) $(HARNESS_SRC) -o $@ $(HARNESS_LDFLAGS)

clean:
	rm -f $(TARGET) $(HARNESS) $(C_OBJECTS) $(C_OBJECTS:.o=.d)

run: $(TARGET)
	$(TARGET)

grid:
	$(MAKE) clean
	$(MAKE) CFLAGS="$(CFLAGS) -DCR_DEBUG_GRID" all

# Offline C/type-check of the QNX platform + cluster_surface against stub
# EGL/GLES2/screen headers (real EGL/screen are BSP-only).  Host compiler.
hostcheck:
	cc -fsyntax-only -std=gnu99 -Wall -D__QNX__ -DPLATFORM_QNX \
	   -Ihostcheck -I../altscreen_render/hostcheck -I../common -I. platform_qnx.c
	cc -fsyntax-only -std=gnu99 -Wall -D__QNX__ -DPLATFORM_QNX \
	   -I../altscreen_render/hostcheck -I../common ../common/cluster_surface.c

.PHONY: all clean run grid hostcheck
