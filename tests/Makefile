# Axiom - host-side shim/JNI tests (development host only, not the console).
#
#   make -C tests run
#
# Compiles every shim, the loader, the fake JNI layer and the tests with the
# host C++ compiler.
CXX      ?= clang++
CXXFLAGS ?= -std=c++17 -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-deprecated-declarations
INC      := -I../src/shims -I../src -I../src/android
SRC      := $(wildcard ../src/shims/*.cpp) ../src/loader.cpp ../src/signal_guard.cpp shims_host_test.cpp

all: shims_host_test fake_jni_host_test loader_host_test asset_layout_host_test signal_guard_host_test log_host_test

shims_host_test: $(SRC) p1_unresolved.txt
	$(CXX) $(CXXFLAGS) $(INC) -o $@ $(SRC) -pthread -Wl,--wrap=mmap -Wl,--wrap=lstat -Wl,--wrap=readlink -Wl,--wrap=fcntl -Wl,--wrap=ioctl

fake_jni_host_test: ../src/android/fake_jni.cpp fake_jni_host_test.cpp ../src/android/jni.h ../src/android/fake_jni.h
	$(CXX) $(CXXFLAGS) $(INC) -o $@ ../src/android/fake_jni.cpp fake_jni_host_test.cpp -pthread

loader_host_test: ../src/loader.cpp loader_host_test.cpp ../src/loader.h
	$(CXX) $(CXXFLAGS) $(INC) -o $@ ../src/loader.cpp loader_host_test.cpp

asset_layout_host_test: asset_layout_host_test.cpp ../src/asset_layout.h
	$(CXX) $(CXXFLAGS) $(INC) -o $@ asset_layout_host_test.cpp

signal_guard_host_test: ../src/signal_guard.cpp ../src/signal_guard.h signal_guard_host_test.cpp
	$(CXX) $(CXXFLAGS) -fno-omit-frame-pointer $(INC) -o $@ ../src/signal_guard.cpp signal_guard_host_test.cpp -pthread

log_host_test: log_host_test.cpp ../src/axiom_log.h
	$(CXX) $(CXXFLAGS) $(INC) -o $@ log_host_test.cpp -pthread

run: all
	./shims_host_test
	./fake_jni_host_test
	./loader_host_test
	./asset_layout_host_test
	./signal_guard_host_test
	./log_host_test

clean:
	rm -f shims_host_test fake_jni_host_test loader_host_test asset_layout_host_test signal_guard_host_test log_host_test

.PHONY: all run clean
