CC = gcc
CFLAGS = -O2 -Wall -Wextra -Isrc -Ivendor
SQLITE_FLAGS = -O2 -Ivendor -DSQLITE_THREADSAFE=1

ifeq ($(OS),Windows_NT)
  EXE = .exe
  LDFLAGS = -lws2_32 -lole32 -lwindowscodecs -luuid
else
  EXE =
  LDFLAGS = -lm -lpthread -ldl -lpng -ljpeg
endif

CORE_SRCS = src/sha256.c src/base64.c src/json.c src/image.c src/persistent_tree.c src/store.c src/rope.c src/quadtree.c src/workspace.c src/http_server.c
CORE_OBJS = $(CORE_SRCS:.c=.o) vendor/sqlite3.o

all: chronova_server$(EXE)

vendor/sqlite3.o: vendor/sqlite3.c vendor/sqlite3.h
	$(CC) $(SQLITE_FLAGS) -c vendor/sqlite3.c -o vendor/sqlite3.o

src/%.o: src/%.c
	$(CC) $(CFLAGS) -c $< -o $@

chronova_server$(EXE): $(CORE_OBJS) src/main.o
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

test_c_backend$(EXE): $(CORE_OBJS) tests/test_c_backend.c
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

test: test_c_backend$(EXE)
	./test_c_backend$(EXE)

clean:
	rm -f src/*.o vendor/*.o chronova_server chronova_server.exe test_c_backend test_c_backend.exe
