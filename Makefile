CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra -std=c99
LDLIBS  ?= -lm
SRC      = src/packbuild.c src/romread.c src/rom.c src/sha1.c src/gen3text.c src/symmap.c src/lz77.c src/png.c src/deflate.c src/zip.c src/maprender.c src/mp2k.c src/world.c src/game.c src/text.c src/script.c src/mon.c src/battle.c src/battle_ui.c src/items.c src/menu.c src/save.c src/audio.c src/naming.c src/pc.c src/field.c src/learn.c src/daycare.c src/specials.c src/gfx.c src/mod.c src/ppu.c src/scene.c src/intro.c src/title.c src/oak.c src/birch.c src/touch.c src/pack.c src/gamedata.c src/debug.c src/dbgfont.c src/launcher.c src/coop.c
LUA_SRC  = $(wildcard third_party/lua/*.c)
LUALIB   = build/liblua.a
# your own ROM dumps (not part of this repository)
ROMS    ?= ../private/roms
ROM_DE  ?= $(ROMS)/Pokemon Feuerrote (G).gba
ROM_US  ?= $(ROMS)/Pokemon - FireRed Version (USA).gba
ROM_LG  ?= $(ROMS)/Pokemon Blattgrune (G).gba
ROM_RUBY ?= $(ROMS)/Pokemon - Rubin-Edition (Germany).gba
ROM_SAPPHIRE ?= $(ROMS)/Pokemon - Saphir-Edition (Germany) (Rev 1).gba
ROM_EMERALD ?= $(ROMS)/Pokemon - Smaragd-Edition (Germany).gba

all: build/romid build/dumpnames build/dumpmons build/mapimg build/mapcheck build/songrender build/songplay build/ember build/ember-edit

build/romid: tools/romid.c $(SRC) $(LUALIB) src/rom.h src/sha1.h
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ tools/romid.c $(SRC) $(LUALIB) $(LDLIBS)

build/dumpnames: tools/dumpnames.c $(SRC) $(LUALIB) src/rom.h src/gen3text.h src/charmap.inc
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ tools/dumpnames.c $(SRC) $(LUALIB) $(LDLIBS)

build/dumpmons: tools/dumpmons.c $(SRC) $(LUALIB) src/*.h src/*.inc src/charmap.inc
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ tools/dumpmons.c $(SRC) $(LUALIB) $(LDLIBS)

build/mapimg: tools/mapimg.c $(SRC) $(LUALIB) src/*.h src/*.inc
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ tools/mapimg.c $(SRC) $(LUALIB) $(LDLIBS)

build/mapcheck: tools/mapcheck.c $(SRC) $(LUALIB) src/*.h src/*.inc
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ tools/mapcheck.c $(SRC) $(LUALIB) $(LDLIBS)

build/songrender: tools/songrender.c $(SRC) $(LUALIB) src/*.h src/*.inc src/noise_table.inc
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ tools/songrender.c $(SRC) $(LUALIB) $(LDLIBS)

build/songplay: tools/songplay.c $(SRC) $(LUALIB) src/*.h src/*.inc src/noise_table.inc
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ tools/songplay.c $(SRC) $(LUALIB) $(LDLIBS) `sdl2-config --cflags --libs`

build/ember-edit: tools/ember_edit.c tools/toolboot.h $(SRC) src/*.h src/*.inc src/*.inc $(LUALIB)
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ tools/ember_edit.c $(SRC) $(LUALIB) $(LDLIBS) `sdl2-config --cflags --libs`

build/ember: src/main.c $(SRC) src/*.h src/*.inc src/*.inc $(LUALIB)
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ src/main.c $(SRC) $(LUALIB) $(LDLIBS) `sdl2-config --cflags --libs`

test: build/romid
	./build/romid "$(ROMS)"/*.gba

asan: tools/worldtest.c $(SRC) src/*.h src/*.inc $(LUALIB)
	@mkdir -p build
	$(CC) -std=c99 -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer -o build/worldtest_asan tools/worldtest.c src/packbuild.c src/romread.c src/rom.c src/sha1.c src/symmap.c src/lz77.c src/world.c src/game.c src/debug.c src/dbgfont.c src/text.c src/script.c src/mon.c src/battle.c src/battle_ui.c src/items.c src/menu.c src/save.c src/audio.c src/naming.c src/pc.c src/field.c src/learn.c src/daycare.c src/specials.c src/ppu.c src/mp2k.c src/gen3text.c src/gfx.c src/png.c src/mod.c src/pack.c src/gamedata.c src/deflate.c src/zip.c $(LUALIB) -lm
	$(CC) -std=c99 -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer -o build/battletest_asan tools/battletest.c src/packbuild.c src/romread.c src/rom.c src/sha1.c src/symmap.c src/lz77.c src/world.c src/game.c src/debug.c src/dbgfont.c src/text.c src/script.c src/mon.c src/battle.c src/battle_ui.c src/items.c src/menu.c src/save.c src/audio.c src/naming.c src/pc.c src/field.c src/learn.c src/daycare.c src/specials.c src/ppu.c src/mp2k.c src/gen3text.c src/gfx.c src/png.c src/mod.c src/pack.c src/gamedata.c src/deflate.c src/zip.c $(LUALIB) -lm
	ASAN_OPTIONS=detect_leaks=0 ./build/battletest_asan "$(ROM_DE)" data/firered_de_rev0.map 200
	./build/worldtest_asan "$(ROM_DE)" data/firered_de_rev0.map 400
	./build/worldtest_asan "$(ROM_US)" data/firered_de_rev0.map 400

# Story bot: plays the whole game headless from tests/story/*.txt (new game -> credits)
CORE_SRC = src/romread.c src/rom.c src/sha1.c src/symmap.c src/lz77.c src/world.c src/game.c src/text.c src/script.c src/mon.c src/battle.c src/battle_ui.c src/items.c src/menu.c src/save.c src/audio.c src/naming.c src/pc.c src/field.c src/learn.c src/daycare.c src/specials.c src/mp2k.c src/gen3text.c src/gfx.c src/mod.c src/pack.c src/gamedata.c src/deflate.c src/zip.c src/debug.c src/dbgfont.c src/ppu.c src/coop.c
build/scenecheck: tools/scenecheck.c $(CORE_SRC) src/png.c src/*.h src/*.inc $(LUALIB)
	@mkdir -p build
	$(CC) -std=c99 -O2 -Wall -Wno-format-truncation -o $@ tools/scenecheck.c $(CORE_SRC) src/packbuild.c src/png.c src/scene.c src/intro.c src/title.c src/oak.c src/birch.c $(LUALIB) -lm

build/launchertest: tools/launchertest.c $(CORE_SRC) src/png.c src/launcher.c src/*.h src/*.inc $(LUALIB)
	@mkdir -p build
	$(CC) -std=c99 -O2 -Wall -Wno-format-truncation -o $@ tools/launchertest.c $(CORE_SRC) src/launcher.c src/packbuild.c src/png.c $(LUALIB) -lm

build/animtest: tools/animtest.c $(CORE_SRC) src/png.c src/*.h src/*.inc $(LUALIB)
	@mkdir -p build
	$(CC) -std=c99 -O2 -Wall -Wno-format-truncation -o $@ tools/animtest.c $(CORE_SRC) src/packbuild.c src/png.c $(LUALIB) -lm

build/cooptest: tools/cooptest.c $(CORE_SRC) src/png.c src/*.h src/*.inc $(LUALIB)
	@mkdir -p build
	$(CC) -std=c99 -O2 -Wall -Wno-format-truncation -o $@ tools/cooptest.c $(CORE_SRC) src/packbuild.c src/png.c $(LUALIB) -lm

build/debugtest: tools/debugtest.c $(CORE_SRC) src/png.c src/*.h src/*.inc $(LUALIB)
	@mkdir -p build
	$(CC) -std=c99 -O2 -Wall -Wno-format-truncation -o $@ tools/debugtest.c $(CORE_SRC) src/packbuild.c src/png.c $(LUALIB) -lm

build/storybot: tools/storybot.c $(CORE_SRC) src/png.c src/*.h src/*.inc $(LUALIB)
	@mkdir -p build
	$(CC) -std=c99 -O2 -Wall -Wno-format-truncation -o $@ tools/storybot.c $(CORE_SRC) src/packbuild.c src/png.c $(LUALIB) -lm

# ember-pack: ROM -> game pack (docs/pack-format.md)
build/ember-pack: tools/ember_pack.c src/romread.c src/rom.c src/sha1.c src/symmap.c src/lz77.c src/world.c src/text.c src/png.c src/deflate.c src/zip.c src/gen3text.c src/pack.c src/gamedata.c src/*.h src/*.inc src/*.inc tools/pack/*.inc $(LUALIB)
	@mkdir -p build
	$(CC) -std=c99 -O2 -Wall -Wno-format-truncation -o $@ tools/ember_pack.c src/romread.c src/rom.c src/sha1.c src/symmap.c src/lz77.c src/world.c src/text.c src/png.c src/deflate.c src/zip.c src/gen3text.c src/pack.c src/gamedata.c $(LUALIB) -lm

story: build/storybot
	tests/story/run_all.sh "$(ROM_DE)"

story-lg: build/storybot
	PFX=lg tests/story/run_all.sh "$(ROM_LG)" data/leafgreen_de_rev0.map

story-rs: build/storybot
	DIR=tests/story_rs PFX=rs tests/story/run_all.sh "$(ROM_RUBY)" data/ruby_de_rev0.map

story-sa: build/storybot
	DIR=tests/story_rs PFX=sa tests/story/run_all.sh "$(ROM_SAPPHIRE)" data/sapphire_de_rev1.map
# Ultra Violet in German: a pack made locally with tools/pack_translate.py (see TODO.md), never distributed
UV_PACK ?= build/packs/Ultra Violet 1.22 (DE).ember
story-uv: build/storybot
	DIR=tests/story_uv PFX=uv tests/story/run_all.sh "$(UV_PACK)" data/firered_de_rev0.map

story-e: build/storybot
	DIR=tests/story_e PFX=e tests/story/run_all.sh "$(ROM_EMERALD)" data/emerald_de_rev0.map

story-asan: $(LUALIB)
	@mkdir -p build
	$(CC) -std=c99 -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer -o build/storybot tools/storybot.c $(CORE_SRC) src/packbuild.c src/png.c $(LUALIB) -lm
	ASAN_OPTIONS=detect_leaks=0 tests/story/run_all.sh "$(ROM_DE)"
	rm -f build/storybot

# Nintendo Switch .nro, built in the devkitPro container (podman or docker)
DEVKIT_IMAGE ?= docker.io/devkitpro/devkita64:latest
CONTAINER    ?= podman
switch:
	$(CONTAINER) run --rm -v $(CURDIR):/work:Z -w /work $(DEVKIT_IMAGE) make -f Makefile.switch

# Starter NSP: HOME menu icon that launches sdmc:/switch/ember/ember.nro (needs your own prod.keys, see tools/build_nsp.sh)
nsp:
	CONTAINER=$(CONTAINER) DEVKIT_IMAGE=$(DEVKIT_IMAGE) sh tools/build_nsp.sh

clean:
	rm -rf build build-switch
# co-op: four players on Route 1 (joining, shared story and people, views, trade, battle, saves, join menus), three in
# Oak's lab (starters); pictures in build/coop/
coop: build/cooptest build/storybot
	@mkdir -p build/coop
	./build/storybot "$(ROM_DE)" data/firered_de_rev0.map tests/coop/lab.txt > build/coop/lab_log.txt
	./build/cooptest "$(ROM_DE)" data/firered_de_rev0.map build/coop/ build/coop/lab.esav

.PHONY: all test asan clean switch nsp story story-lg story-rs story-sa story-e story-uv story-asan coop

# Lua 5.4 (third_party/lua, MIT licence) as a static library
$(LUALIB): $(LUA_SRC) third_party/lua/*.h
	@mkdir -p build/lua
	cd build/lua && $(CC) -O2 -std=gnu99 -w -c $(addprefix ../../,$(LUA_SRC))
	ar rcs $@ build/lua/*.o

# Windows .zip (MinGW-w64 cross build in a container, see tools/containers/windows.Containerfile)
WIN_IMAGE ?= localhost/ember-mingw
windows:
	$(CONTAINER) image exists $(WIN_IMAGE) || $(CONTAINER) build -t $(WIN_IMAGE) -f tools/containers/windows.Containerfile tools/containers
	$(CONTAINER) run --rm -v $(CURDIR):/work:Z -w /work $(WIN_IMAGE) make -j2 -f Makefile.windows
.PHONY: windows

# Linux release .tar.gz (built on Ubuntu 22.04 in a container for an older glibc)
LINUX_IMAGE ?= localhost/ember-linux
linux:
	$(CONTAINER) image exists $(LINUX_IMAGE) || $(CONTAINER) build -t $(LINUX_IMAGE) -f tools/containers/linux.Containerfile tools/containers
	$(CONTAINER) run --rm -v $(CURDIR):/work:Z -w /work $(LINUX_IMAGE) make -j2 linux-package
linux-package:
	rm -rf build-linux && mkdir -p build-linux/ember-linux/data build-linux/ember-linux/mods build-linux/lua
	cd build-linux/lua && $(CC) -O2 -std=gnu99 -w -c $(addprefix ../../,$(LUA_SRC))
	ar rcs build-linux/liblua.a build-linux/lua/*.o
	$(CC) -O2 -Wall -std=c99 -o build-linux/ember-linux/ember src/main.c $(SRC) build-linux/liblua.a -lm `sdl2-config --cflags --libs`
	$(CC) -O2 -Wall -std=c99 -o build-linux/ember-linux/ember-edit tools/ember_edit.c $(SRC) build-linux/liblua.a -lm `sdl2-config --cflags --libs`
	strip build-linux/ember-linux/ember build-linux/ember-linux/ember-edit
	cp data/*.map data/*.refs build-linux/ember-linux/data/
	cp -r mods/lib mods/README.md build-linux/ember-linux/mods/
	cp LICENSE build-linux/ember-linux/ && cp docs/linux.txt build-linux/ember-linux/README.txt
	cd build-linux && tar czf ember-linux-x86_64.tar.gz ember-linux
.PHONY: linux linux-package

# Android .apk (NDK + SDL2, no Gradle; see tools/build_android.sh). ABIS="arm64-v8a" for a quicker build.
android:
	tools/build_android.sh
.PHONY: android
