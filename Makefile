# MariaDB Connector/C flags: mariadb_config (Arch, Debian, Fedora, Alpine), then mysql_config, then pkg-config
DB_CONFIG := $(firstword $(shell command -v mariadb_config mariadb-config mysql_config 2>/dev/null))
DB_CFLAGS := $(if $(DB_CONFIG),$(shell $(DB_CONFIG) --include),$(shell pkg-config --cflags libmariadb 2>/dev/null))
DB_LIBS   := $(if $(DB_CONFIG),$(shell $(DB_CONFIG) --libs),$(shell pkg-config --libs libmariadb 2>/dev/null || echo -lmariadb))

CC      ?= gcc
SAN     ?=
CFLAGS  ?= -O2 -g -Wall -Wextra -Wno-unused-parameter -D_GNU_SOURCE -pthread -Isrc \
           $(DB_CFLAGS) \
           $(if $(SAN),-fsanitize=$(SAN) -fno-omit-frame-pointer,)
LDFLAGS += $(if $(SAN),-fsanitize=$(SAN),)
LDLIBS  := -lrt -lpthread -lcrypt $(DB_LIBS) -lm

BUILD := build
BIN   := bin

COMMON  := $(addprefix $(BUILD)/common/,util.o log.o protocol.o rbac.o client.o)
CORE    := $(addprefix $(BUILD)/daemon/,config.o db.o wal.o ledger.o audit.o inventory.o auth.o orders.o pipeline.o reports.o handler.o)
CGILIB  := $(BUILD)/cgi/cgi.o

DAEMONS := $(BIN)/stored $(BIN)/payment_worker $(BIN)/fulfilment_worker $(BIN)/gateway
TOOLS   := $(BIN)/storectl $(BIN)/loadgen $(BIN)/auditor $(BIN)/test_robust
CGIS    := $(addprefix $(BIN)/cgi/,login.cgi catalog.cgi cart.cgi checkout.cgi admin.cgi reports.cgi)

all: $(DAEMONS) $(TOOLS) $(CGIS)

core: $(DAEMONS) $(TOOLS)

$(BUILD)/%.o: src/%.c $(wildcard src/*/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/libcore.a: $(COMMON) $(CORE)
	ar rcs $@ $^

$(BIN)/stored: $(BUILD)/daemon/main.o $(BUILD)/libcore.a
	@mkdir -p $(BIN)
	$(CC) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(BIN)/payment_worker: $(BUILD)/workers/payment_worker.o $(BUILD)/workers/worker_common.o $(BUILD)/libcore.a
	@mkdir -p $(BIN)
	$(CC) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(BIN)/fulfilment_worker: $(BUILD)/workers/fulfilment_worker.o $(BUILD)/workers/worker_common.o $(BUILD)/libcore.a
	@mkdir -p $(BIN)
	$(CC) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(BIN)/gateway: $(BUILD)/workers/gateway.o $(BUILD)/libcore.a
	@mkdir -p $(BIN)
	$(CC) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(BIN)/%: $(BUILD)/tools/%.o $(BUILD)/libcore.a
	@mkdir -p $(BIN)
	$(CC) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(BIN)/cgi/%.cgi: $(BUILD)/cgi/%.o $(CGILIB) $(BUILD)/libcore.a
	@mkdir -p $(BIN)/cgi
	$(CC) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(BIN)/test_robust: $(BUILD)/tests/test_robust.o $(BUILD)/libcore.a
	@mkdir -p $(BIN)
	$(CC) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(BUILD)/tests/%.o: tests/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

test: all $(BIN)/test_robust
	bash tests/run_tests.sh

clean:
	rm -rf $(BUILD) $(BIN)

.PHONY: all core test clean
