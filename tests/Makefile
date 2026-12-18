# Host-side unit tests for the portable SOF core (Linux/macOS, g++ or clang++)
CXX ?= g++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -Werror -g -fsanitize=address,undefined
ROOT := ..
SOF := $(ROOT)/src/sof
OUT := $(ROOT)/build/tests

FW := $(ROOT)/firmware/intel/sof/community/sof-glk.ri
TPLG := $(ROOT)/firmware/intel/sof-tplg/sof-glk-da7219.tplg

all: run

$(OUT):
	mkdir -p $(OUT)

$(OUT)/test_boot_sim: test_boot_sim.cpp $(SOF)/sof_dsp.cpp $(SOF)/*.h | $(OUT)
	$(CXX) $(CXXFLAGS) -o $@ test_boot_sim.cpp $(SOF)/sof_dsp.cpp

run: $(OUT)/test_boot_sim
	$(OUT)/test_boot_sim $(FW)

clean:
	rm -rf $(OUT)

.PHONY: all run clean
