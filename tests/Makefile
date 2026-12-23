# Axiom - host-side shim tests (development host only, not the console).
#
#   make -C tests run
#
# Compiles every shim, the loader and the test with the host C++ compiler.
CXX      ?= clang++
CXXFLAGS ?= -std=c++17 -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-deprecated-declarations
INC      := -I../src/shims -I../src
SRC      := $(wildcard ../src/shims/*.cpp) ../src/loader.cpp shims_host_test.cpp

all: shims_host_test

shims_host_test: $(SRC) p1_unresolved.txt
	$(CXX) $(CXXFLAGS) $(INC) -o $@ $(SRC) -pthread

run: shims_host_test
	./shims_host_test

clean:
	rm -f shims_host_test

.PHONY: all run clean
