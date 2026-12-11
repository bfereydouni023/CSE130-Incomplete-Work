# Assignment 1 — Command-line Memory

Run `make` in this directory to build `memory` with Clang. The program
reads one command from standard input and resolves relative paths from its
working directory.

```sh
printf 'set\nexample.txt\n5\nhello' | ./memory
printf 'get\nexample.txt\n' | ./memory
```

A successful `set` prints `OK` followed by a newline. It replaces the target
file with up to the requested number of bytes, accepting early EOF and
ignoring extra bytes. A successful `get` copies the file to standard output
byte for byte and requires EOF immediately after the filename's newline.
Errors go to standard error and return exit status 1.

Run `make clean` to remove the executable and object files.
