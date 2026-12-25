# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors

# Convenience wrapper for the dependency-free DSP core + tests (no CMake/JUCE needed).
CXX      ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic -Wconversion -Wno-sign-conversion -Icore/include -I../../shared/dsp/include -I../../shared/ui/include

# One object per topic, so a change in one file of tests/cases compiles only that file.
OBJECTS := $(patsubst tests/%.cpp,build/make/%.o,tests/test_main.cpp $(wildcard tests/cases/*.cpp))

build/themis_tests: $(OBJECTS)
	$(CXX) $(CXXFLAGS) $(OBJECTS) -o $@

build/make/%.o: tests/%.cpp Makefile
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

-include $(OBJECTS:.o=.d)

# The files are compiled on every core: one after another they take several times as long.
JOBS ?= $(shell nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 2)

.PHONY: test clean
test:
	@$(MAKE) --no-print-directory -j$(JOBS) build/themis_tests
	./build/themis_tests

clean:
	rm -rf build
