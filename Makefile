# pn-hybrid host build (recompiler library, CLI, tests).
# Production/Android builds use CMakeLists.txt; this Makefile is the
# dependency-free host path used by CI and the E2E verifier.
CXX ?= g++
CC  ?= gcc
CXXFLAGS ?= -std=c++17 -O2 -g -Wall -Wextra -Werror=return-type
CFLAGS   ?= -std=c11  -O2 -g -Wall -Wextra -Werror=return-type
INC = -Irecomp/include -Iruntime/include
LDLIBS = -lsqlite3 -lz

OUT = build
RLIB = $(addprefix $(OUT)/, binary.o mips.o analysis.o arm64.o pipeline.o db.o report.o iso_build.o)
RT   = $(addprefix $(OUT)/, pnrt.o pn_interp.o pn_decode.o pn_disc.o)
TOOLS = $(OUT)/pnrecomp.o
TESTS = $(OUT)/test_main.o $(OUT)/fixture.o

.PHONY: all test e2e corpus verify-corpus seed clean

all: $(OUT)/pnrecomp $(OUT)/pn_unit $(OUT)/pncorpus

$(OUT):
	mkdir -p $(OUT)

$(OUT)/%.o: recomp/src/%.cpp | $(OUT)
	$(CXX) $(CXXFLAGS) $(INC) -MMD -c $< -o $@

$(OUT)/%.o: runtime/%.c | $(OUT)
	$(CC) $(CFLAGS) -Iruntime/include -MMD -c $< -o $@

$(OUT)/pnrecomp.o: tools/pnrecomp.cpp | $(OUT)
	$(CXX) $(CXXFLAGS) $(INC) -MMD -c $< -o $@

$(OUT)/pncorpus.o: tools/pncorpus.cpp | $(OUT)
	$(CXX) $(CXXFLAGS) $(INC) -MMD -c $< -o $@

$(OUT)/pncorpus: $(RLIB) $(OUT)/pncorpus.o $(RT)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDLIBS)

# generate the legal homebrew test corpus (see tools/pncorpus.cpp)
corpus: $(OUT)/pncorpus
	$(OUT)/pncorpus -o corpus -n 128

# verify every corpus disc: interpreter oracle vs recompiled ARM64 under qemu
verify-corpus: $(OUT)/pnrecomp $(OUT)/pncorpus
	bash scripts/run-corpus.sh corpus

$(OUT)/test_main.o: tests/test_main.cpp | $(OUT)
	$(CXX) $(CXXFLAGS) $(INC) -MMD -c $< -o $@

$(OUT)/fixture.o: tests/fixture.cpp | $(OUT)
	$(CXX) $(CXXFLAGS) $(INC) -MMD -c $< -o $@

$(OUT)/pnrecomp: $(RLIB) $(TOOLS) $(RT)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDLIBS)

$(OUT)/pn_unit: $(RLIB) $(RT) $(TESTS)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDLIBS)

test: $(OUT)/pn_unit
	./$(OUT)/pn_unit

# Full E2E: real aarch64 assemble+link+qemu execution against the oracle.
# scripts/run-e2e.sh locates or provisions the cross toolchain.
e2e: $(OUT)/pnrecomp $(OUT)/pn_unit
	PN_E2E=1 ./$(OUT)/pn_unit

seed: e2e
	cp -f $(OUT)/testdata/compat.sqlite compat/pn-compat-seed.sqlite
	@echo "seed db updated: compat/pn-compat-seed.sqlite"

clean:
	rm -rf $(OUT)

-include $(wildcard $(OUT)/*.d)

# -------- Windows cross build (mingw-w64): pnrecomp.exe + pn-gui.exe -------
# Provision the toolchain with scripts/setup-mingw-toolchain.sh (apt-get
# download + dpkg -x, no root needed) and the two vendored Windows-only
# dependencies with tools/fetch-win-deps.sh (SQLite amalgamation for the
# CLI DB, miniz for .gz disc input). Outputs land in build/win/.
MINGW ?= third_party/mingw/x/usr/bin
WCC  := $(MINGW)/x86_64-w64-mingw32-gcc-posix
WCXX := $(MINGW)/x86_64-w64-mingw32-g++-posix
WOUT = build/win
WLIB = $(addprefix $(WOUT)/, binary.o mips.o analysis.o arm64.o pipeline.o iso_build.o)
WRT  = $(addprefix $(WOUT)/, pnrt.o pn_interp.o pn_decode.o pn_disc.o)
WDEP = -Irecomp/include -Iruntime/include -Ithird_party/win-dl/sqlite -Ithird_party/win-dl/miniz
WFLAGS = -O2 -Werror=return-type -D_WIN32_WINNT=0x0601

.PHONY: win win-clean

$(WOUT):
	mkdir -p $(WOUT)

$(WOUT)/%.o: recomp/src/%.cpp | $(WOUT)
	$(WCXX) -std=c++17 $(WFLAGS) $(WDEP) -c $< -o $@

$(WOUT)/%.o: runtime/%.c | $(WOUT)
	$(WCC) -std=c11 $(WFLAGS) -Iruntime/include -c $< -o $@

$(WOUT)/sqlite3.o: third_party/win-dl/sqlite/sqlite3.c | $(WOUT)
	$(WCC) -O2 -c $< -DSQLITE_THREADSAFE=0 -o $@

$(WOUT)/miniz.o: third_party/win-dl/miniz/miniz.c | $(WOUT)
	$(WCC) -O2 -c $< -o $@

$(WOUT)/pnrecomp.o: tools/pnrecomp.cpp | $(WOUT)
	$(WCXX) -std=c++17 $(WFLAGS) $(WDEP) -c $< -o $@

$(WOUT)/db.o: recomp/src/db.cpp | $(WOUT)
	$(WCXX) -std=c++17 $(WFLAGS) $(WDEP) -c $< -o $@

$(WOUT)/report.o: recomp/src/report.cpp | $(WOUT)
	$(WCXX) -std=c++17 $(WFLAGS) $(WDEP) -c $< -o $@

$(WOUT)/pnrecomp.exe: $(WOUT)/pnrecomp.o $(WOUT)/db.o $(WOUT)/report.o $(WLIB) $(WRT) $(WOUT)/sqlite3.o $(WOUT)/miniz.o
	$(WCXX) -O2 -o $@ $^ -static -static-libgcc -static-libstdc++

$(WOUT)/bridge.o: apps/win32/bridge.cpp | $(WOUT)
	$(WCXX) -std=c++17 $(WFLAGS) $(WDEP) -c $< -o $@

$(WOUT)/gui.o: apps/win32/gui.c | $(WOUT)
	$(WCC) -std=c11 $(WFLAGS) $(WDEP) -c $< -o $@

$(WOUT)/pn-gui.exe: $(WOUT)/gui.o $(WOUT)/bridge.o $(WLIB) $(WRT) $(WOUT)/miniz.o
	$(WCXX) -O2 -municode -mwindows -o $@ $^ -static -static-libgcc -static-libstdc++ -lgdi32 -lcomdlg32 -lshell32 -lole32 -lcomctl32

win: $(WOUT)/pnrecomp.exe $(WOUT)/pn-gui.exe
	@echo "windows build: $(WOUT)/pnrecomp.exe $(WOUT)/pn-gui.exe"

win-clean:
	rm -rf $(WOUT)
