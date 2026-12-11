# Assignment 3 — Concurrent Data Structures

Run `make` to build `queue.o` and `rwlock.o`. The build uses the course
headers from this directory or the adjacent `resources-main` repository.
Link the object files with your test program using `-pthread`.

The bounded FIFO queue stores caller-owned pointers. Pushes wait while the
queue is full, and pops wait while it is empty. Queue destruction releases
the queue's storage. The caller remains responsible for the stored objects.

The reader-writer lock allows concurrent readers and exclusive writers.
Under contention, `READERS` favors readers and `WRITERS` favors writers.
`N_WAY` admits up to `n` readers per writer handoff while both sides are
waiting. Without a waiting writer, readers may continue past the quota.
A writer can enter once active readers leave if no readers are waiting.
With `n = 0`, the lock favors a waiting writer.

Join all threads using a queue or lock before destroying it. Run
`make clean` to remove the object files.
