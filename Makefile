# Convenience wrapper around idf.py for the projects in this repo.
#
# Set PROJECT to choose which subdirectory to build (default: ble_mesh).
# Example:
#   make PROJECT=ble_mesh build
#   make all                      # build + flash + monitor for PROJECT
#
# Usage:
#   make           # equivalent to `make build`
#   make setup     # set target to esp32s3 (once after clone)
#   make build     # build firmware
#   make flash     # flash to PORT (default /dev/ttyACM0)
#   make monitor   # open serial monitor
#   make all       # build + flash + monitor
#   make erase     # erase entire flash
#   make fullclean # remove build artifacts
#   make menuconfig
#   make format    # apply clang-format to PROJECT/main/*.{cpp,hpp}
#   make format-check

SHELL := /bin/bash

IDF_PATH ?= $(HOME)/esp-idf/6.0
PORT     ?= /dev/ttyACM0
TARGET   ?= esp32s3
PROJECT  ?= ble_mesh

# Run any idf.py invocation through a single shell so that export.sh and idf.py
# share the same environment, and cd into the selected project directory.
IDF       = . $(IDF_PATH)/export.sh >/dev/null && cd $(PROJECT) && idf.py
IDF_PORT  = $(IDF) -p $(PORT)

.PHONY: build setup all flash monitor erase clean fullclean menuconfig reconfigure size format format-check help

build:
	$(IDF) build

setup:
	$(IDF) set-target $(TARGET)

all: build
	$(IDF_PORT) flash monitor

flash:
	$(IDF_PORT) flash

monitor:
	$(IDF_PORT) monitor

erase:
	$(IDF_PORT) erase-flash

clean:
	$(IDF) clean

fullclean:
	$(IDF) fullclean

menuconfig:
	$(IDF) menuconfig

reconfigure:
	$(IDF) reconfigure

size:
	$(IDF) size

# Sources to format: the project's own main/ plus the shared components/ at the
# repo root. Per-project components/ are also covered if a project ever adds one.
SOURCES_TO_FORMAT = $(wildcard \
    $(PROJECT)/main/*.cpp $(PROJECT)/main/*.hpp \
    $(PROJECT)/components/*/*.cpp $(PROJECT)/components/*/*.hpp \
    components/*/*.cpp components/*/*.hpp)

format:
	clang-format -i $(SOURCES_TO_FORMAT)

format-check:
	clang-format --dry-run -Werror $(SOURCES_TO_FORMAT)

help:
	@echo "Targets (PROJECT=$(PROJECT)):"
	@echo "  setup       - idf.py set-target $(TARGET)"
	@echo "  build       - idf.py build"
	@echo "  flash       - idf.py -p $(PORT) flash"
	@echo "  monitor     - idf.py -p $(PORT) monitor"
	@echo "  all         - build + flash + monitor"
	@echo "  erase       - erase entire flash"
	@echo "  clean       - idf.py clean"
	@echo "  fullclean   - idf.py fullclean"
	@echo "  menuconfig  - idf.py menuconfig"
	@echo "  format      - clang-format -i on $(PROJECT)/main sources"
	@echo "  format-check"
	@echo "Variables: IDF_PATH=$(IDF_PATH) PORT=$(PORT) TARGET=$(TARGET) PROJECT=$(PROJECT)"

# Default target
.DEFAULT_GOAL := build
