# fancontrol-gui — сборка и установка.
#
#   make                  собрать build/fancontrol-gui и build/fancontrol-helper
#   make check            собрать и запустить тесты (tests/run-tests.sh)
#   sudo make install     установить в систему (PREFIX по умолчанию /usr)
#   sudo make uninstall   удалить из системы
#   make clean            удалить build/
#
# Зависимости (Linux Mint / Ubuntu):
#   sudo apt install build-essential pkg-config libgtk-3-dev libxapp-dev
#
# Обычно проще пользоваться обёрткой: ./build.sh (см. README.ru.md).

VERSION     := 1.1
PREFIX      ?= /usr
BINDIR      ?= $(PREFIX)/bin
LIBEXECDIR  ?= $(PREFIX)/libexec
DATADIR     ?= $(PREFIX)/share
APP_ID      := org.fancontrol.gui

CC          ?= cc
CFLAGS      ?= -O2
WARNFLAGS   := -std=gnu11 -Wall -Wextra -Wno-unused-parameter -D_GNU_SOURCE
LDFLAGS     ?=
PKG_CONFIG  ?= pkg-config

# gtk+-3.0 — интерфейс; xapp — значок в трее (X-Apps, родной для Linux Mint)
PKG_MODULES := gtk+-3.0 xapp
PKG_CFLAGS  := $(shell $(PKG_CONFIG) --cflags $(PKG_MODULES) 2>/dev/null)
PKG_LIBS    := $(shell $(PKG_CONFIG) --libs $(PKG_MODULES) 2>/dev/null)

CPPFLAGS    += $(PKG_CFLAGS) \
               -DG_LOG_DOMAIN='"fancontrol"' \
               -DVERSION='"$(VERSION)"' \
               -DHELPER_INSTALL_PATH='"$(LIBEXECDIR)/fancontrol-helper"' \
               -DDEV_ICON_DIR='"$(abspath data/icons/hicolor)"'
LDLIBS      += $(PKG_LIBS) -lm

BUILD     := build
SRC       := src
GUI_SRCS  := $(SRC)/main.c $(SRC)/settings_ui.c $(SRC)/hwmon.c $(SRC)/config.c $(SRC)/control.c \
             $(SRC)/helper_client.c $(SRC)/autostart.c
GUI_OBJS  := $(patsubst $(SRC)/%.c,$(BUILD)/%.o,$(GUI_SRCS))
HEADERS   := $(wildcard $(SRC)/*.h)

.PHONY: all check check-deps clean install uninstall

all: $(BUILD)/fancontrol-gui $(BUILD)/fancontrol-helper

check-deps:
	@$(PKG_CONFIG) --exists $(PKG_MODULES) 2>/dev/null || { \
		echo "ОШИБКА: не найдены пакеты разработки для $(PKG_MODULES)."; \
		echo "Установите их и повторите сборку:"; \
		echo "    sudo apt install build-essential pkg-config libgtk-3-dev libxapp-dev"; \
		exit 1; }

$(BUILD)/fancontrol-gui: $(GUI_OBJS)
	$(CC) $(LDFLAGS) -o $@ $(GUI_OBJS) $(LDLIBS)

$(BUILD)/%.o: $(SRC)/%.c $(HEADERS) | $(BUILD) check-deps
	$(CC) $(WARNFLAGS) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

# Помощник намеренно ни от чего не зависит, кроме libc: он работает от root.
$(BUILD)/fancontrol-helper: $(SRC)/helper/fancontrol-helper.c | $(BUILD)
	$(CC) $(WARNFLAGS) $(CFLAGS) -o $@ $<

$(BUILD):
	mkdir -p $(BUILD)

check: all
	./tests/run-tests.sh

# Путь к помощнику в политике polkit должен совпадать с тем, что записан в
# fancontrol-gui при сборке (HELPER_INSTALL_PATH), поэтому PREFIX при сборке и
# установке должен быть одним и тем же.
install: all
	install -Dm755 $(BUILD)/fancontrol-gui $(DESTDIR)$(BINDIR)/fancontrol-gui
	install -Dm755 $(BUILD)/fancontrol-helper $(DESTDIR)$(LIBEXECDIR)/fancontrol-helper
	install -Dm644 data/$(APP_ID).desktop $(DESTDIR)$(DATADIR)/applications/$(APP_ID).desktop
	install -Dm644 data/icons/hicolor/scalable/apps/$(APP_ID).svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/$(APP_ID).svg
	install -Dm644 data/icons/hicolor/scalable/apps/$(APP_ID)-hot.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/$(APP_ID)-hot.svg
	sed 's|@HELPER_PATH@|$(LIBEXECDIR)/fancontrol-helper|' data/$(APP_ID).policy.in > $(BUILD)/$(APP_ID).policy
	install -Dm644 $(BUILD)/$(APP_ID).policy $(DESTDIR)$(DATADIR)/polkit-1/actions/$(APP_ID).policy
	-update-desktop-database "$(DESTDIR)$(DATADIR)/applications" 2>/dev/null
	-gtk-update-icon-cache -q -t -f "$(DESTDIR)$(DATADIR)/icons/hicolor" 2>/dev/null

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/fancontrol-gui \
	      $(DESTDIR)$(LIBEXECDIR)/fancontrol-helper \
	      $(DESTDIR)$(DATADIR)/applications/$(APP_ID).desktop \
	      $(DESTDIR)$(DATADIR)/polkit-1/actions/$(APP_ID).policy \
	      $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/$(APP_ID).svg \
	      $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/$(APP_ID)-hot.svg

clean:
	rm -rf $(BUILD)
