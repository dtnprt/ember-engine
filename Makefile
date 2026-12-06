CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra -std=c99
LDLIBS  ?= -lm
SRC      = src/rom.c src/sha1.c src/gen3text.c src/symmap.c src/lz77.c src/png.c src/maprender.c src/mp2k.c src/world.c src/game.c src/text.c src/script.c src/mon.c src/battle.c

all: build/romid build/dumpnames build/dumpmons build/mapimg build/mapcheck build/songrender build/songplay build/viewer

build/romid: tools/romid.c $(SRC) src/rom.h src/sha1.h
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ tools/romid.c $(SRC) $(LDLIBS)

build/dumpnames: tools/dumpnames.c $(SRC) src/rom.h src/gen3text.h src/charmap.inc
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ tools/dumpnames.c $(SRC) $(LDLIBS)

build/dumpmons: tools/dumpmons.c $(SRC) src/*.h src/charmap.inc
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ tools/dumpmons.c $(SRC) $(LDLIBS)

build/mapimg: tools/mapimg.c $(SRC) src/*.h
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ tools/mapimg.c $(SRC) $(LDLIBS)

build/mapcheck: tools/mapcheck.c $(SRC) src/*.h
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ tools/mapcheck.c $(SRC) $(LDLIBS)

build/songrender: tools/songrender.c $(SRC) src/*.h src/noise_table.inc
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ tools/songrender.c $(SRC) $(LDLIBS)

build/songplay: tools/songplay.c $(SRC) src/*.h src/noise_table.inc
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ tools/songplay.c $(SRC) $(LDLIBS) `sdl2-config --cflags --libs`

build/viewer: tools/viewer.c $(SRC) src/*.h src/noise_table.inc
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ tools/viewer.c $(SRC) $(LDLIBS) `sdl2-config --cflags --libs`

test: build/romid
	./build/romid ../roms/*.gba

asan: tools/worldtest.c $(SRC) src/*.h
	@mkdir -p build
	$(CC) -std=c99 -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer -o build/worldtest_asan tools/worldtest.c src/rom.c src/sha1.c src/symmap.c src/lz77.c src/world.c src/game.c src/text.c src/script.c src/mon.c src/battle.c
	$(CC) -std=c99 -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer -o build/battletest_asan tools/battletest.c src/rom.c src/sha1.c src/symmap.c src/lz77.c src/world.c src/game.c src/text.c src/script.c src/mon.c src/battle.c src/gen3text.c -lm
	ASAN_OPTIONS=detect_leaks=0 ./build/battletest_asan ../roms/"Pokemon Feuerrote (G).gba" data/firered_de_rev0.map 200
	./build/worldtest_asan ../roms/"Pokemon Feuerrote (G).gba" data/firered_de_rev0.map 400
	./build/worldtest_asan ../roms/"Pokemon - FireRed Version (USA).gba" data/firered_de_rev0.map 400

clean:
	rm -rf build
.PHONY: all test asan clean
