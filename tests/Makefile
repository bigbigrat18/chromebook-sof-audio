# Host-side unit tests for the portable SOF core (Linux/macOS, g++ or clang++)
CXX ?= g++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -Werror -g -fsanitize=address,undefined
ROOT := ..
SOF := $(ROOT)/src/sof
OUT := $(ROOT)/build/tests

FW := $(ROOT)/firmware/intel/sof/community/sof-glk.ri
TPLG := $(ROOT)/firmware/intel/sof-tplg/sof-glk-da7219.tplg

CORE := $(SOF)/sof_dsp.cpp $(SOF)/sof_tplg.cpp $(SOF)/sof_pipe.cpp

all: run

$(OUT):
	mkdir -p $(OUT)

$(OUT)/test_boot_sim: test_boot_sim.cpp $(CORE) $(SOF)/*.h | $(OUT)
	$(CXX) $(CXXFLAGS) -o $@ test_boot_sim.cpp $(CORE)

$(OUT)/test_tplg: test_tplg.cpp $(SOF)/sof_tplg.cpp $(SOF)/sof_pipe.cpp $(SOF)/*.h | $(OUT)
	$(CXX) $(CXXFLAGS) -o $@ test_tplg.cpp $(SOF)/sof_tplg.cpp $(SOF)/sof_pipe.cpp

run: $(OUT)/test_boot_sim $(OUT)/test_tplg
	$(OUT)/test_boot_sim $(FW) $(TPLG)
	$(OUT)/test_tplg $(TPLG)

clean:
	rm -rf $(OUT)

.PHONY: all run clean
