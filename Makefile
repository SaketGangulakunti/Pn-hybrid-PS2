# pn-hybrid host build (recompiler library, CLI, tests).
# Production/Android builds use CMakeLists.txt; this Makefile is the
# dependency-free host path used by CI and the E2E verifier.
CXX ?= g++
CC  ?= gcc
CXXFLAGS ?= -std=c++17 -O2 -g -Wall -Wextra -Werror=return-type
CFLAGS   ?= -std=c11  -O2 -g -Wall -Wextra -Werror=return-type
INC = -Irecomp/include -Iruntime/include
SQLITE = third_party/sqlite/sqlite3.c
LDLIBS =

OUT = build
RLIB = $(addprefix $(OUT)/, binary.o disc.o apksig.o mips.o analysis.o arm64.o pipeline.o db.o report.o sqlite3.o)
RT   = $(addprefix $(OUT)/, pnrt.o pn_interp.o pn_decode.o pn_disc.o)
TOOLS = $(OUT)/pnrecomp.o
TESTS = $(OUT)/test_main.o $(OUT)/fixture.o

.PHONY: all test e2e seed clean

all: $(OUT)/pnrecomp $(OUT)/pn_unit

$(OUT):
	mkdir -p $(OUT)

$(OUT)/%.o: recomp/src/%.cpp | $(OUT)
	$(CXX) $(CXXFLAGS) $(INC) -MMD -c $< -o $@

$(OUT)/%.o: runtime/%.c | $(OUT)
	$(CC) $(CFLAGS) -Iruntime/include -MMD -c $< -o $@

$(OUT)/sqlite3.o: third_party/sqlite/sqlite3.c | $(OUT)
	$(CC) $(CFLAGS) -Ithird_party/sqlite -MMD -c $< -o $@ -DSQLITE_THREADSAFE=0

$(OUT)/pnrecomp.o: tools/pnrecomp.cpp | $(OUT)
	$(CXX) $(CXXFLAGS) $(INC) -MMD -c $< -o $@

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
