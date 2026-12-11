# Assignment 4 — Multithreaded HTTP Server

Run `make` in this directory to build with Clang and the course helper
archive. The build uses the archive and headers from `load_repo.sh` or
from the adjacent `resources-main` repository.

```sh
./httpserver -t 4 8080 2>audit.log
```

The port is required. The worker count defaults to four. Launch the
server from the directory containing the files it should serve. The main
thread dispatches connections to a fixed pool of workers.

GET opens a file snapshot, and PUT stages the request body before committing
an atomic replacement. Workers synchronize file operations and audit
entries for the same URI. Transfers for independent requests can proceed
concurrently, and an interrupted upload leaves the previous file intact.

The server writes one audit record per request to standard error, using
the intended response status. It recognizes both `RequestID` and
`Request-Id` and logs `0` when the header is absent.

Run `make clean` to remove the executable and object files.
