CC = clang
CFLAGS = -Wall -Wextra -Werror -pedantic

.PHONY: all clean

all: memory

memory: memory.o
	$(CC) $(LDFLAGS) -o $@ $^

memory.o: memory.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

clean:
	rm -f memory *.o
