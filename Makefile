# Build the standalone ShogiVar XBoard/CECP engine with gcc/clang.
#   make            -> svengine
#   make clean
# The engine reuses backend.c unchanged (bar the CompMain split) plus a no-op
# frontend. Point it at the data files with  SHOGIVAR_DATA=../Data ./svengine

CC     ?= cc
CFLAGS ?= -O2 -w
INCS    = -I. -I..

svengine: backend.c nullfront.c svengine.c config.h
	$(CC) $(CFLAGS) $(INCS) -o $@ backend.c nullfront.c svengine.c

clean:
	rm -f svengine svengine.exe *.o *.obj

.PHONY: clean
