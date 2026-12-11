CC = clang
CFLAGS = -Wall -Wextra -Werror -pedantic

RESOURCES = ../resources-main/asgn2/library
ARCH = $(shell uname -m)
PLATFORM = $(shell uname -s)
HELPERS = $(RESOURCES)/bin/$(ARCH)/asgn2_helper_funcs.a

ifeq ($(PLATFORM),Darwin)
HELPERS = $(RESOURCES)/bin/$(ARCH)/asgn2_helper_funcs_mac.a
endif

ifneq ($(wildcard asgn2_helper_funcs.a),)
HELPERS = asgn2_helper_funcs.a
endif

CPPFLAGS += -I. -I$(RESOURCES)

.PHONY: all clean

all: httpserver

httpserver: httpserver.o $(HELPERS)
	$(CC) $(LDFLAGS) -o $@ $^

httpserver.o: httpserver.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

clean:
	rm -f httpserver *.o
