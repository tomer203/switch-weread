.DEFAULT_GOAL := all

IMAGE := devkitpro/devkita64@sha256:1fc388c3a0d34bd2045a6dadcb1020e069d5f876a187fd705de14b4440c00282
HOST_CXX ?= c++
HOST_FLAGS := -std=c++17 -Wall -Wextra -Werror -g -Isrc -Ivendor
HOST_LIBS = $(shell pkg-config --cflags --libs libxml-2.0 jansson libcurl libarchive SDL2_image SDL2_ttf sdl2) -lmbedcrypto

.PHONY: all docker check smoke preview package clean
all:
	$(MAKE) -f switch.mk

docker:
	docker run --rm --user "$$(id -u):$$(id -g)" -v "$(CURDIR):/work" -w /work $(IMAGE) make

build/host:
	mkdir -p $@

build/host/sonic.o: vendor/sonic.c vendor/sonic.h | build/host
	$(CC) -O2 -Ivendor -c $< -o $@

check: build/host/sonic.o | build/host
	$(HOST_CXX) $(HOST_FLAGS) src/voice.cpp build/host/sonic.o src/__tests__/voice.spec.cpp $(HOST_LIBS) -o build/host/voice.spec
	./build/host/voice.spec
	$(HOST_CXX) $(HOST_FLAGS) src/highlights.cpp src/document.cpp src/__tests__/highlights.spec.cpp $(HOST_LIBS) -o build/host/highlights.spec
	./build/host/highlights.spec
	$(HOST_CXX) $(HOST_FLAGS) src/settings.cpp src/__tests__/settings.spec.cpp $(shell pkg-config --cflags --libs jansson) -o build/host/settings.spec
	./build/host/settings.spec
	$(HOST_CXX) $(HOST_FLAGS) src/document.cpp src/__tests__/document.spec.cpp $(HOST_LIBS) -o build/host/document.spec
	./build/host/document.spec
	$(HOST_CXX) $(HOST_FLAGS) src/shelf.cpp src/__tests__/shelf.spec.cpp $(HOST_LIBS) -o build/host/shelf.spec
	./build/host/shelf.spec
	$(HOST_CXX) $(HOST_FLAGS) src/view.cpp src/document.cpp src/reader.cpp src/__tests__/view.spec.cpp $(HOST_LIBS) -o build/host/view.spec
	./build/host/view.spec
	$(HOST_CXX) $(HOST_FLAGS) src/reading.cpp src/sync.cpp src/reader.cpp src/protocol.cpp src/__tests__/reading.spec.cpp $(HOST_LIBS) -o build/host/reading.spec
	./build/host/reading.spec
	$(HOST_CXX) $(HOST_FLAGS) src/login.cpp src/__tests__/login.spec.cpp $(shell pkg-config --cflags --libs jansson libcurl) -o build/host/login.spec
	./build/host/login.spec
	$(HOST_CXX) $(HOST_FLAGS) src/protocol.cpp src/__tests__/protocol.spec.cpp -lmbedcrypto -o build/host/protocol.spec
	./build/host/protocol.spec
	$(HOST_CXX) $(HOST_FLAGS) src/reader.cpp src/__tests__/reader.spec.cpp $(HOST_LIBS) -o build/host/reader.spec
	./build/host/reader.spec

	$(HOST_CXX) $(HOST_FLAGS) src/sync.cpp src/reader.cpp src/reading.cpp src/protocol.cpp src/__tests__/sync.spec.cpp $(HOST_LIBS) -o build/host/sync.spec
	./build/host/sync.spec
	$(HOST_CXX) $(HOST_FLAGS) src/downloads.cpp src/document.cpp src/reader.cpp src/protocol.cpp src/__tests__/downloads.spec.cpp $(HOST_LIBS) -o build/host/downloads.spec
	./build/host/downloads.spec

	$(HOST_CXX) $(HOST_FLAGS) src/pagination.cpp src/downloads.cpp src/document.cpp src/reader.cpp src/protocol.cpp src/__tests__/pagination.spec.cpp $(HOST_LIBS) -o build/host/pagination.spec
	./build/host/pagination.spec

preview: | build/host
	$(HOST_CXX) $(HOST_FLAGS) src/view.cpp src/document.cpp src/reader.cpp src/downloads.cpp src/protocol.cpp src/pagination.cpp src/preview.cpp $(HOST_LIBS) -o build/host/preview
	./build/host/preview build/preview

smoke: | build/host
	$(HOST_CXX) $(HOST_FLAGS) src/client.cpp src/highlights.cpp src/shelf.cpp src/document.cpp src/reading.cpp src/sync.cpp src/login.cpp src/protocol.cpp src/reader.cpp src/__tests__/client.spec.cpp $(HOST_LIBS) -o build/host/client.spec
	./build/host/client.spec

package:
	test -s dist/switch/switch-weread/switch-weread.nro
	test -s dist/licenses/devkitpro/packages.txt
	cp README.md CONTRIBUTING.md LICENSE THIRD_PARTY_NOTICES.md credentials.example.json dist/
	mkdir -p dist/licenses
	cp vendor/weread-reference-LICENSE vendor/source-han-serif-LICENSE vendor/source-han-sans-LICENSE vendor/sonic-LICENSE vendor/lxgw-wenkai-lite-LICENSE dist/licenses/
	cp vendor/qrcodegen.h dist/licenses/qrcodegen-MIT.txt
	mkdir -p build
	cd dist && zip -q -r - switch/switch-weread/switch-weread.nro README.md CONTRIBUTING.md LICENSE THIRD_PARTY_NOTICES.md credentials.example.json licenses > ../build/switch-weread.zip
	mv build/switch-weread.zip dist/switch-weread.zip

clean:
	rm -rf build dist
