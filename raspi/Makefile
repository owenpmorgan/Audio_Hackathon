# Host build of the dvx library, test harnesses and benchmark.
# Needs a C compiler (gcc/clang; on Windows use WSL or MSYS2) and Python 3 + numpy/scipy.
CC ?= cc
CFLAGS ?= -O2 -std=c99 -Wall -Wextra -Wshadow -Ifirmware/dvx -Ifirmware/bench
PY ?= python3
LIB = firmware/dvx/dvx.c
HDR = firmware/dvx/dvx.h firmware/dvx/dvx_config.h

all: build/dvx_render build/dvx_render_ref build/dvx_bench build/check_header

build/dvx_render: $(LIB) firmware/host_test/dvx_render.c $(HDR)
	@mkdir -p build
	$(CC) $(CFLAGS) $(DEFS) -o $@ $(LIB) firmware/host_test/dvx_render.c -lm

# float storage, 1 s delay: the closest match to the paper's model
build/dvx_render_ref: $(LIB) firmware/host_test/dvx_render.c $(HDR)
	@mkdir -p build
	$(CC) $(CFLAGS) -DDVX_DELAY_MAX=44100 -DDVX_DELAY_Q15=0 -DDVX_FDN_Q15=0 -o $@ $(LIB) firmware/host_test/dvx_render.c -lm

build/dvx_bench: $(LIB) firmware/bench/dvx_bench.c firmware/host_test/dvx_bench_host.c firmware/dvx/dvx_default_preset.h $(HDR)
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ $(LIB) firmware/bench/dvx_bench.c firmware/host_test/dvx_bench_host.c -lm

build/check_header: firmware/host_test/check_header.c firmware/dvx/dvx_default_preset.h $(HDR)
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ firmware/host_test/check_header.c

build/mean.dvx: tools/export_coefs.py golden/dvx_golden.py
	$(PY) -I tools/export_coefs.py --mean -o $@

test: all build/mean.dvx
	./build/check_header build/mean.dvx
	$(PY) -I golden/test_c_vs_golden.py
	./build/dvx_bench

bench: build/dvx_bench
	./build/dvx_bench

clean:
	rm -rf build
.PHONY: all test bench clean
