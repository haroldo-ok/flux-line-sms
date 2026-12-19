# FLUXLINE — banked SMS build: code in banks 0/1, video + sidecar + title in 2..
DEVKIT ?= $(HOME)/.devkitsms
CC     := sdcc
CFLAGS := -mz80 -I$(DEVKIT)/include -Igen -Isrc --peep-file $(DEVKIT)/include/peep-rules.txt --max-allocs-per-node 100000 --opt-code-speed
LDFLAGS:= -mz80 --no-std-crt0 --data-loc 0xC000
OBJS   := build/main.rel build/trackstream.rel build/track_tables.rel build/assets.rel

all: fluxline.sms

build/%.rel: src/%.c gen/video_data.h gen/assets.h gen/track_tables.h gen/banks.h | build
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

# --- offline pipeline: 3D track -> frames -> tile stream; ships -> sprites ---
assets:
	python3 tools/track.py out gen
	python3 tools/assets.py
	gcc -O3 -march=native -ffast-math -o tools/render tools/render.c -lm
	./tools/render out/track_tris.bin out/track_cams.bin out/frames.bin
	python3 tools/encode_nt.py out/frames.bin 2007 6400 gen --slot0 96 --tile-y 11 --budget 15000
	python3 tools/pack.py gen/video_blob.bin out/sidecar.bin out/title.bin out/data_blob.bin gen/banks.h

playtest: fluxline.sms
	$(DEVKIT)/bin/smstest fluxline.sms tests/playtest.txt

clean:
	rm -rf build fluxline.sms
.PHONY: all assets playtest clean
