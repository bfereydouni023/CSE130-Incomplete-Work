CC = clang
CFLAGS = -Wall -Wextra -Werror -pedantic

COURSE_LIBRARY = ../resources-main/asgn4/library
ARCH = $(shell uname -m)
HELPERS = $(COURSE_LIBRARY)/bin/$(ARCH)/asgn4_helper_funcs.a

ifneq ($(wildcard asgn4_helper_funcs.a),)
HELPERS = asgn4_helper_funcs.a
endif

CPPFLAGS += -I. -I$(COURSE_LIBRARY)

.PHONY: all clean

all: httpserver

httpserver: httpserver.o $(HELPERS)
	$(CC) $(LDFLAGS) -pthread -o $@ $^

httpserver.o: httpserver.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -pthread -c -o $@ $<

clean:
	rm -f httpserver *.o
