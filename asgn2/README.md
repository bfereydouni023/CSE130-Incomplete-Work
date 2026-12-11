# Assignment 2 — HTTP Server

Run `make` from this directory to build `httpserver` with Clang. The build
uses the course helper library from the adjacent `resources-main` directory.
It also supports the course layout with the helper archive and headers
installed directly in this directory.

Start the server from the directory whose files you want to serve. For
example, from this directory:

```sh
./httpserver 8080
```

From another terminal, upload a file and read it back:

```sh
curl -i -T ./example.txt http://localhost:8080/upload.txt
curl -i http://localhost:8080/upload.txt
```

The server handles one HTTP/1.1 request per connection. GET returns the
file's bytes. PUT streams its declared body into a temporary file and
renames it into place after receiving the complete body. The server
accepts only the assignment's single-component URI syntax and serves
regular files in its working directory.

Use Ctrl-C to stop the server and `make clean` to remove build products.
