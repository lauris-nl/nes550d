MODULE_NAME = nes
MODULE_OBJS = \
    $(BUILD_DIR)/nes550d.o \
    $(BUILD_DIR)/nes_core.o \
    $(BUILD_DIR)/nes_audio_ml.o \
    $(BUILD_DIR)/nes_rom.o \
    $(BUILD_DIR)/nes_config.o

TOP_DIR = ../..
include $(TOP_DIR)/modules/Makefile

CFLAGS += -I. -Wno-error

# The interpreter and tile renderer are the camera's measured hot path.
$(BUILD_DIR)/nes_core.o: CFLAGS += -O3

.DEFAULT_GOAL := $(BUILD_DIR)/module_complete
