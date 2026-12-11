CC = clang
CFLAGS = -Wall -Wextra -Werror -pedantic

COURSE_HEADERS = ../resources-main/asgn3/library
QUEUE_HEADER = $(firstword $(wildcard queue.h) $(COURSE_HEADERS)/queue.h)
RWLOCK_HEADER = $(firstword $(wildcard rwlock.h) $(COURSE_HEADERS)/rwlock.h)
CPPFLAGS += -I. -I$(COURSE_HEADERS)

.PHONY: all clean

all: queue.o rwlock.o

queue.o: queue.c $(QUEUE_HEADER)
	$(CC) $(CPPFLAGS) $(CFLAGS) -pthread -c -o $@ $<

rwlock.o: rwlock.c $(RWLOCK_HEADER)
	$(CC) $(CPPFLAGS) $(CFLAGS) -pthread -c -o $@ $<

clean:
	rm -f queue.o rwlock.o
