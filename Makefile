CC ?= cc
CFLAGS = -std=c17 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic -Wshadow -Werror -O2 -g
LDFLAGS =

# make SANITIZE=address,undefined
ifdef SANITIZE
CFLAGS += -fsanitize=$(SANITIZE) -fno-sanitize-recover=all -fno-omit-frame-pointer
LDFLAGS += -fsanitize=$(SANITIZE)
endif

BUILD = build
SOURCES = $(wildcard src/*.c)
OBJECTS = $(SOURCES:src/%.c=$(BUILD)/%.o)
CORE = $(BUILD)/rules.o $(BUILD)/wire.o $(BUILD)/reliable.o

.PHONY: all test clean

all: mastermind

mastermind: $(OBJECTS)
	$(CC) $(LDFLAGS) -o $@ $^

$(BUILD)/%.o: src/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<

$(BUILD)/test_core: tests/test_core.c $(CORE)
	$(CC) $(CFLAGS) -Isrc $(LDFLAGS) -o $@ $^

test: mastermind $(BUILD)/test_core
	./$(BUILD)/test_core
	python3 -m unittest discover -s tests -v

clean:
	rm -rf $(BUILD) mastermind

-include $(OBJECTS:.o=.d)
