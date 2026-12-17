# Cerebrum - Debian x86-64
# Reproducible upstream __DATE__ metadata for the release.
export SOURCE_DATE_EPOCH ?= 1797465600
NET = nn-1a298aa575a0.nnue
CC ?= gcc
PREFIX ?= /usr/local
PYTHON ?= python3
SF ?= stockfish
CFG ?= config.toml
MODE ?= portable
OUT ?= cerebrum
OBJ = build/$(MODE)
SOURCES = benchmark bitbase kxk bitboard endgame evaluate main material misc movegen movepick pawns position psqt search tbprobe thread timeman tt uci ucioption numa settings polybook nnue sfnet sf_features params
OBJECTS = $(addprefix $(OBJ)/,$(addsuffix .o,$(SOURCES)))
COMMON = -std=c17 -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-missing-field-initializers -fno-strict-aliasing -fwrapv -D_GNU_SOURCE -include src/c17-libc.h -DNDEBUG -DIS_64BIT -DNNUE -DNNUE_EMBEDDED -DUSE_SSE2 -pthread -Ibuild
OPT ?= -O3
EXTRA ?=
ifeq ($(MODE),frozen)
COMMON += -DFROZEN
$(OBJECTS): build/frozen.h
endif
.DEFAULT_GOAL := all
.PHONY: all native shared avx2 frozen clean pgo asan tsan install test bench match tune verify check-net
all: $(OUT)
$(OUT): $(OBJECTS)
	$(CC) $(OPT) $(EXTRA) $(LDFLAGS) $^ -lm -pthread $(LIBS) -o $@
$(OBJ)/%.o: src/%.c
	@mkdir -p $(OBJ)
	$(CC) $(COMMON) $(OPT) $(EXTRA) $(CFLAGS) -MMD -MP -c $< -o $@
# Generate compact three-piece tables from source, also for offline builds.
HOSTCC ?= cc
shared native avx2 asan tsan pgo: build/kxk_data.h build/kpk_data.h
build/kxk_data.h: tools/kxkgen.c
	@mkdir -p build
	$(HOSTCC) -std=c17 -O3 -Wall -Wextra $< -o build/kxkgen
	./build/kxkgen > $@.tmp && mv $@.tmp $@
$(OBJ)/kxk.o: build/kxk_data.h
build/kpk_data.h: tools/kpkgen.c build/kxk_data.h
	$(HOSTCC) -std=c17 -O3 -Wall -Wextra -Ibuild $< -o build/kpkgen
	./build/kpkgen > $@.tmp && mv $@.tmp $@
$(OBJ)/bitbase.o: build/kpk_data.h
$(OBJ)/nnue.o: $(NET) | check-net
-include $(OBJECTS:.o=.d)
native:
	$(MAKE) MODE=native OUT=cerebrum-native EXTRA="-march=native -flto"
shared:
	$(MAKE) MODE=shared OUT=cerebrum-shared EXTRA="-march=native -flto -DSFNET_SHARED"
avx2:
	$(MAKE) MODE=avx2 OUT=cerebrum-avx2 EXTRA="-march=x86-64-v3"
frozen: cerebrum
	./cerebrum --config $(CFG) --emit-header > build/frozen.h.tmp
	mv build/frozen.h.tmp build/frozen.h
	$(MAKE) MODE=frozen OUT=cerebrum-frozen EXTRA="-march=native -flto"
pgo:
	rm -rf build/profile build/pgo
	$(MAKE) MODE=pgo OUT=cerebrum-pgo EXTRA="-march=native -flto -fprofile-generate=$(CURDIR)/build/profile -fprofile-update=atomic"
	./cerebrum-pgo bench 16 1 11 default depth
	rm -rf build/pgo
	$(MAKE) MODE=pgo OUT=cerebrum-pgo EXTRA="-march=native -flto -fprofile-use=$(CURDIR)/build/profile -fprofile-correction"
asan:
	$(MAKE) MODE=asan OUT=cerebrum-asan OPT="-O1 -g" EXTRA="-fsanitize=address,undefined -fno-omit-frame-pointer -no-pie"
tsan:
	$(MAKE) MODE=tsan OUT=cerebrum-tsan OPT="-O1 -g" EXTRA="-fsanitize=thread -no-pie"
$(NET):
	sh scripts/network.sh
check-net: $(NET)
	sha256sum -c network.sha256
test: cerebrum check-net test-core
	$(PYTHON) tests/check.py ./cerebrum
	$(PYTHON) tests/test_tune.py
	$(PYTHON) tests/test_match.py
	$(PYTHON) tests/config.py ./cerebrum
	$(PYTHON) tests/gui.py ./cerebrum
	$(PYTHON) tests/state.py ./cerebrum
	$(PYTHON) tests/board.py ./cerebrum
	$(PYTHON) tests/protocol.py ./cerebrum
	$(PYTHON) tests/uci_limits.py ./cerebrum
	$(PYTHON) tests/polybook.py ./cerebrum
	$(PYTHON) tests/search.py ./cerebrum
	$(PYTHON) tests/kpk_uci.py ./cerebrum
	./cerebrum --validate-config config.toml
verify: cerebrum check-net
	$(PYTHON) tests/check.py ./cerebrum --reference $(SF) --strict-options --all960 --random 100 --stress 30
	$(PYTHON) tests/nnue.py ./cerebrum $(SF) --final --all960
bench: cerebrum
	./cerebrum bench 16 1 8 default depth
match: cerebrum
	$(PYTHON) tools/match.py --engine ./cerebrum --baseline $(SF) --games 20 --tc 1+0.01 --out results/local-match
tune: cerebrum
	$(PYTHON) tools/tune.py --engine ./cerebrum --games 40 --nodes 2000 --output optimized.toml
install: cerebrum
	install -Dm755 cerebrum $(DESTDIR)$(PREFIX)/bin/cerebrum
clean:
	rm -rf build micro cerebrum-force-avx2 cerebrum-scalar cerebrum cerebrum-native cerebrum-shared cerebrum-avx2 cerebrum-pgo cerebrum-frozen cerebrum-asan cerebrum-tsan

.PHONY: micro
micro: native
	$(CC) $(COMMON) -O3 -march=native -flto -Isrc tools/micro.c $(addprefix build/native/,$(addsuffix .o,$(filter-out main,$(SOURCES)))) -lm $(LIBS) -o micro

.PHONY: compare accuracy
compare: native
	$(PYTHON) tools/compare.py ./cerebrum-native $(SF)
accuracy: native
	$(PYTHON) tools/accuracy.py ./cerebrum-native $(SF)


.PHONY: test-core
CORE_TEST_FLAGS = -std=c17 -O3 -D_GNU_SOURCE -DIS_64BIT -DUSE_SSE2 -DNNUE -pthread -Ibuild -Isrc -ffunction-sections -Wl,--gc-sections
BOARD_TEST_SRC = src/position.c src/bitboard.c src/movegen.c src/psqt.c src/misc.c
test-core: build/kxk_data.h build/kpk_data.h check-net
	$(CC) $(CORE_TEST_FLAGS) tests/nnue_cache.c src/sf_features.c $(BOARD_TEST_SRC) -o build/test-cache
	./build/test-cache $(NET)
	$(CC) $(CORE_TEST_FLAGS) tests/clock.c src/timeman.c -lm -o build/test-clock
	./build/test-clock
	$(CC) $(CORE_TEST_FLAGS) tests/tt.c src/tt.c -o build/test-tt
	./build/test-tt
	$(CC) $(CORE_TEST_FLAGS) tests/kxk.c src/kxk.c $(BOARD_TEST_SRC) -o build/test-kxk
	./build/test-kxk
	$(CC) $(CORE_TEST_FLAGS) tests/kpk.c src/bitbase.c src/kxk.c $(BOARD_TEST_SRC) -o build/test-kpk
	./build/test-kpk
	$(CC) $(CORE_TEST_FLAGS) tests/move_validity.c $(BOARD_TEST_SRC) -o build/move-validity
	$(PYTHON) tests/board.py --corpus >build/move-validity.fen
	./build/move-validity <build/move-validity.fen
	$(CC) $(CORE_TEST_FLAGS) tests/exchange.c $(BOARD_TEST_SRC) -o build/test-exchange
	./build/test-exchange <build/move-validity.fen
	$(CC) $(CORE_TEST_FLAGS) tests/nnue_leb.c -o build/test-leb
	./build/test-leb
