# proto/cw - CW beacon decoder prototype (outside the main build)
CC ?= gcc
CFLAGS = -O2 -Wall -Wextra -I../../core
ROOT = ../..
all: cwsim cwd
cwsim: cwsim.c
	$(CC) $(CFLAGS) -o $@ $< -L$(ROOT) -ltwist -Wl,-rpath,$(abspath $(ROOT)) -lm
cwd: cwd.c $(ROOT)/core/wavread.c
	$(CC) $(CFLAGS) -o $@ cwd.c $(ROOT)/core/wavread.c -lfftw3 -lm
clean:
	rm -f cwsim cwd *.wav *.txt
.PHONY: all clean
