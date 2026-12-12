# make                        -> native build, loads EvalFile (default nn-62ef826d1a6d.nnue) from the working directory
# make EMBED=1                -> bakes NET (below) into the executable, no external .nnue file needed at runtime
# make EMBED=1 NET=whatever.nnue  -> embed a specific net instead (old format, the SF16.1 big net, or the experimental v16 net -- the engine auto-detects which of the three it is at startup, same as it does for an external file)
# make FATHOM=1                -> Syzygy support (put Fathom's tbprobe.c/.h, tbconfig.h, tbchess.c in ./fathom/)
# make pgo                     -> full Profile-Guided Optimization build (works with EMBED=1 and FATHOM=1)

CXX      ?= g++
CC       ?= gcc
.DEFAULT_GOAL := all
ARCH     ?= -march=native
CXXFLAGS ?= -O3 -std=c++17 -pthread -DNDEBUG -flto -fno-exceptions -fno-rtti
CXXFLAGS += $(ARCH)
# static link so the exe runs without MinGW DLLs (libstdc++-6.dll, libgcc, libwinpthread)
LDFLAGS  ?= -static -flto

SRC       = engine.cpp
ifeq ($(OS),Windows_NT)
EXE := .exe
endif

NET ?= nn-baff1ede1f90.nnue
ifdef EMBED
CXXFLAGS += -DEMBED_NNUE
OBJ += nnue_blob.o
embed_nnue$(EXE): embed_nnue.cpp
	$(CXX) -O2 -std=c++17 embed_nnue.cpp -o embed_nnue$(EXE)
nnue_blob.cpp: $(NET) embed_nnue$(EXE)
	./embed_nnue$(EXE) $(NET) nnue_blob.cpp
nnue_blob.o: nnue_blob.cpp
	$(CXX) -O1 -std=c++17 -c nnue_blob.cpp -o nnue_blob.o
endif

ifdef FATHOM
CXXFLAGS += -DUSE_FATHOM -Ifathom
OBJ += fathom_tbprobe.o
endif

all: engine

fathom_tbprobe.o: fathom/tbprobe.c
	$(CC) -O3 $(ARCH) -flto -Ifathom -c $< -o $@

engine: $(SRC) $(OBJ)
	$(CXX) $(CXXFLAGS) $(SRC) $(OBJ) -o $@$(EXE) $(LDFLAGS)

pgo:
	$(MAKE) clean
	$(MAKE) engine CXXFLAGS="$(CXXFLAGS) -fprofile-generate" LDFLAGS="$(LDFLAGS) -fprofile-generate"
	./engine$(EXE) bench 13
	rm -f engine$(EXE)
	$(MAKE) engine CXXFLAGS="$(CXXFLAGS) -fprofile-use -fprofile-correction" LDFLAGS="$(LDFLAGS) -fprofile-use"
	rm -f *.gcda

clean:
	rm -f engine engine.exe *.o *.gcda nnue_blob.cpp embed_nnue embed_nnue.exe
