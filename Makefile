# FLUXLINE — banked SMS build: code in banks 0/1, video + sidecar + title in 2..
DEVKIT ?= $(HOME)/.devkitsms
CC     := sdcc
CFLAGS := -mz80 -I$(DEVKIT)/include -Igen -Isrc --peep-file $(DEVKIT)/include/peep-rules.txt --max-allocs-per-node 100000 --opt-code-speed
LDFLAGS:= -mz80 --no-std-crt0 --data-loc 0xC000
OBJS   := build/main.rel build/trackstream.rel build/game_data.rel build/video_data.rel build/assets.rel build/music.rel

all: fluxline.sms

build/%.rel: src/%.c gen/video_data.h gen/assets.h gen/game_data.h gen/banks.h gen/music.h | build
	$(CC) $(CFLAGS) -c $< -o $@
build/%.rel: gen/%.c | build
	$(CC) $(CFLAGS) -c $< -o $@
build:
	mkdir -p build

build/fluxline.ihx: $(OBJS)
	$(CC) -o $@ $(LDFLAGS) $(DEVKIT)/lib/crt0_sms.rel $(OBJS) $(DEVKIT)/lib/SMSlib.lib

fluxline.sms: build/fluxline.ihx out/data_blob.bin
	$(DEVKIT)/bin/ihx2sms build/fluxline.ihx build/fluxline_code.sms
	python3 tools/mkrom.py build/fluxline_code.sms out/data_blob.bin $@

# --- offline pipeline: 3D pieces -> frames -> piece streams; ships -> sprites ---
assets:
	python3 tools/pieces.py out
	gcc -O3 -march=native -ffast-math -o tools/render tools/render.c -lm
	./tools/render out/pieces_tris.bin out/pieces_cams.bin out/pframes.bin
	python3 tools/assets.py
	python3 tools/gen_tables.py out/pieces.json gen
	python3 tools/music.py gen
	python3 tools/encode_pieces.py out/pframes.bin out/pieces.json gen --slot0 124 --tile-y 2 --budget 14000
	python3 tools/pack.py gen/video_blob.bin out/sidecar.bin out/title.bin out/thumbs.bin out/data_blob.bin gen/banks.h out/race_tiles.bin out/tables.bin

playtest: fluxline.sms
	$(DEVKIT)/bin/smstest fluxline.sms tests/playtest.txt
	$(DEVKIT)/bin/smstest fluxline.sms tests/tracks.txt
	$(DEVKIT)/bin/smstest fluxline.sms tests/weapons.txt
	$(DEVKIT)/bin/smstest fluxline.sms tests/gravity.txt
	$(DEVKIT)/bin/smstest fluxline.sms tests/timetrial.txt
	$(DEVKIT)/bin/smstest fluxline.sms tests/save.txt
	$(DEVKIT)/bin/smstest fluxline.sms tests/championship.txt

clean:
	rm -rf build fluxline.sms
.PHONY: all assets playtest clean
