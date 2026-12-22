CC := gcc
CFLAGS := -std=c11 -O2 -Wall -Wextra -Werror -I./c_src
LDFLAGS := -ldl -lm -pthread

BUILD_DIR := build
TARGET := $(BUILD_DIR)/scrcpy_xess_core

SRCS := \
	c_src/common.c \
	c_src/adb_monitor.c \
	c_src/adb_boost.c \
	c_src/dg2_translator.c \
	c_src/dg2_vulkan_compute.c \
	c_src/xess_bridge.c \
	c_src/scrcpy_proto.c \
	c_src/sps_parser.c \
	c_src/keymapper.c \
	c_src/overlay_draw.c \
	c_src/video_pipeline.c \
	c_src/main.c

OBJS := $(patsubst c_src/%.c,$(BUILD_DIR)/%.o,$(SRCS))

.PHONY: all clean test

all: $(TARGET)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/%.o: c_src/%.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) $^ -o $@ $(LDFLAGS)

test: $(TARGET)
	./$(TARGET) --test-self

clean:
	rm -rf $(BUILD_DIR)
