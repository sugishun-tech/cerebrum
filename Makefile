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
SOURCES = benchmark bitbase bitboard endgame evaluate main material misc movegen movepick pawns position psqt search tbprobe thread timeman tt uci ucioption numa settings polybook nnue sfnet sf_features params
OBJECTS = $(addprefix $(OBJ)/,$(addsuffix .o,$(SOURCES)))
COMMON = -std=c17 -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-missing-field-initializers -fno-strict-aliasing -fwrapv -D_GNU_SOURCE -include src/c17-libc.h -DNDEBUG -DIS_64BIT -DNNUE -DNNUE_EMBEDDED -DUSE_SSE2 -pthread -Ibuild
OPT ?= -O3
EXTRA ?=
ifeq ($(MODE),frozen)
COMMON += -DFROZEN
$(OBJECTS): build/frozen.h
endif
.DEFAULT_GOAL := all
.PHONY: all native avx2 frozen clean pgo asan tsan install test bench match tune verify check-net
all: $(OUT)
$(OUT): $(OBJECTS)
	$(CC) $(OPT) $(EXTRA) $(LDFLAGS) $^ -lm -pthread $(LIBS) -o $@
$(OBJ)/%.o: src/%.c
	@mkdir -p $(OBJ)
	$(CC) $(COMMON) $(OPT) $(EXTRA) $(CFLAGS) -MMD -MP -c $< -o $@
$(OBJ)/nnue.o: $(NET) | check-net
-include $(OBJECTS:.o=.d)
native:
	$(MAKE) MODE=native OUT=cerebrum-native EXTRA="-march=native -flto"
avx2:
	$(MAKE) MODE=avx2 OUT=cerebrum-avx2 EXTRA="-march=x86-64-v3"
frozen: cerebrum
	./cerebrum --config $(CFG) --emit-header > build/frozen.h.tmp
	mv build/frozen.h.tmp build/frozen.h
	$(MAKE) MODE=frozen OUT=cerebrum-frozen EXTRA="-march=native -flto"
pgo:
	rm -rf build/profile build/pgo
	$(MAKE) MODE=pgo OUT=cerebrum-pgo EXTRA="-march=native -fprofile-generate=$(CURDIR)/build/profile -fprofile-update=atomic"
	./cerebrum-pgo bench 16 1 7 default depth
	rm -rf build/pgo
	$(MAKE) MODE=pgo OUT=cerebrum-pgo EXTRA="-march=native -fprofile-use=$(CURDIR)/build/profile -fprofile-correction"
asan:
	$(MAKE) MODE=asan OUT=cerebrum-asan OPT="-O1 -g" EXTRA="-fsanitize=address,undefined -fno-omit-frame-pointer -no-pie"
tsan:
	$(MAKE) MODE=tsan OUT=cerebrum-tsan OPT="-O1 -g" EXTRA="-fsanitize=thread -no-pie"
$(NET):
	sh scripts/network.sh
check-net: $(NET)
	sha256sum -c network.sha256
test: cerebrum check-net
	$(PYTHON) tests/check.py ./cerebrum
	$(PYTHON) tests/test_tune.py
	$(PYTHON) tests/config.py ./cerebrum
	$(PYTHON) tests/gui.py ./cerebrum
	$(PYTHON) tests/state.py ./cerebrum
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
	rm -rf build micro cerebrum-scalar cerebrum cerebrum-native cerebrum-avx2 cerebrum-pgo cerebrum-frozen cerebrum-asan cerebrum-tsan

.PHONY: micro
micro: native
	$(CC) $(COMMON) -O3 -march=native -flto -Isrc tools/micro.c $(addprefix build/native/,$(addsuffix .o,$(filter-out main,$(SOURCES)))) -lm $(LIBS) -o micro

.PHONY: compare accuracy
compare: native
	$(PYTHON) tools/compare.py ./cerebrum-native $(SF)
accuracy: native
	$(PYTHON) tools/accuracy.py ./cerebrum-native $(SF)
