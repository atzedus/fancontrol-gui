# fancontrol-gui — сборка и установка.
#
#   make                  собрать build/fancontrol-gui и build/fancontrol-helper
#   make check            собрать и запустить тесты (tests/run-tests.sh)
#   sudo make install     установить в систему (PREFIX по умолчанию /usr)
#   sudo make uninstall   удалить из системы
#   make clean            удалить build/
#   make pot              обновить po/fancontrol-gui.pot — список строк для перевода
#                         (после изменения текстов в коде; затем msgmerge -U po/ru.po …)
#
# Зависимости (Linux Mint / Ubuntu):
#   sudo apt install build-essential pkg-config libgtk-3-dev libxapp-dev gettext
#
# Обычно проще пользоваться обёрткой: ./build.sh (см. README.ru.md).

VERSION     := 0.1.0
PREFIX      ?= /usr
BINDIR      ?= $(PREFIX)/bin
LIBEXECDIR  ?= $(PREFIX)/libexec
DATADIR     ?= $(PREFIX)/share
LOCALEDIR   ?= $(DATADIR)/locale
APP_ID      := org.fancontrol.gui
# Домен перевода: share/locale/<язык>/LC_MESSAGES/<домен>.mo
GETTEXT_PACKAGE := fancontrol-gui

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
               -DDEV_ICON_DIR='"$(abspath data/icons/hicolor)"' \
               -DLOCALEDIR='"$(LOCALEDIR)"' \
               -DDEV_LOCALE_DIR='"$(abspath $(BUILD))/locale"'
LDLIBS      += $(PKG_LIBS) -lm

BUILD     := build
SRC       := src
GUI_SRCS  := $(SRC)/main.c $(SRC)/settings_ui.c $(SRC)/hwmon.c $(SRC)/config.c $(SRC)/control.c \
             $(SRC)/helper_client.c $(SRC)/autostart.c $(SRC)/i18n.c
GUI_OBJS  := $(patsubst $(SRC)/%.c,$(BUILD)/%.o,$(GUI_SRCS))
HEADERS   := $(wildcard $(SRC)/*.h)

# Переводы интерфейса: po/<язык>.po -> build/locale/<язык>/LC_MESSAGES/<домен>.mo
LANGS     := $(patsubst po/%.po,%,$(wildcard po/*.po))
MOFILES   := $(foreach l,$(LANGS),$(BUILD)/locale/$l/LC_MESSAGES/$(GETTEXT_PACKAGE).mo)

.PHONY: all check check-deps clean install uninstall pot

all: $(BUILD)/fancontrol-gui $(BUILD)/fancontrol-helper $(MOFILES)

check-deps:
	@$(PKG_CONFIG) --exists $(PKG_MODULES) 2>/dev/null || { \
		echo "ОШИБКА: не найдены пакеты разработки для $(PKG_MODULES)."; \
		echo "Установите их и повторите сборку:"; \
		echo "    sudo apt install build-essential pkg-config libgtk-3-dev libxapp-dev gettext"; \
		exit 1; }
	@command -v msgfmt >/dev/null 2>&1 || { \
		echo "ОШИБКА: нет msgfmt — он нужен для сборки переводов (пакет gettext)."; \
		echo "    sudo apt install gettext"; \
		exit 1; }

$(BUILD)/fancontrol-gui: $(GUI_OBJS)
	$(CC) $(LDFLAGS) -o $@ $(GUI_OBJS) $(LDLIBS)

# Объекты зависят и от Makefile: номер версии и пути задаются в нём, и после
# их изменения всё должно пересобраться заново.
$(BUILD)/%.o: $(SRC)/%.c $(HEADERS) Makefile | $(BUILD) check-deps
	$(CC) $(WARNFLAGS) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/locale/%/LC_MESSAGES/$(GETTEXT_PACKAGE).mo: po/%.po
	mkdir -p $(dir $@)
	msgfmt --check -o $@ $<

# Список всех переводимых строк кода. После изменения текстов:
#   make pot && msgmerge -U po/ru.po po/fancontrol-gui.pot
pot:
	xgettext --language=C --from-code=UTF-8 --no-location --foreign-user \
	  --package-name=$(GETTEXT_PACKAGE) --package-version=$(VERSION) \
	  --copyright-holder='Roman A. Grigorovich' \
	  --msgid-bugs-address='https://github.com/atzedus/fancontrol-gui/issues' \
	  --keyword=_ --keyword=_n:1,2 -o po/$(GETTEXT_PACKAGE).pot \
	  $(filter-out $(SRC)/i18n.c,$(GUI_SRCS)) $(SRC)/helper/fancontrol-helper.c
	sed -i -e '1s/.*/# Translation template for fancontrol-gui./' \
	  -e 's/Copyright (C) YEAR/Copyright (C) '$$(date +%Y)'/' \
	  -e '/^# FIRST AUTHOR /d' po/$(GETTEXT_PACKAGE).pot

# Помощник намеренно ни от чего не зависит, кроме libc: он работает от root.
# Перевод его сообщений — из того же каталога, что и у интерфейса.
$(BUILD)/fancontrol-helper: $(SRC)/helper/fancontrol-helper.c Makefile | $(BUILD)
	$(CC) $(WARNFLAGS) -DLOCALEDIR='"$(LOCALEDIR)"' $(CFLAGS) -o $@ $<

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
	@for l in $(LANGS); do \
		install -Dm644 $(BUILD)/locale/$$l/LC_MESSAGES/$(GETTEXT_PACKAGE).mo \
			$(DESTDIR)$(LOCALEDIR)/$$l/LC_MESSAGES/$(GETTEXT_PACKAGE).mo; done
# Кэш пунктов меню и значков обновляется в самой системе. При установке в
# чистый каталог (DESTDIR — так собираются пакеты) этого делать нельзя: иначе
# в пакет попадёт пустой icon-theme.cache вместо системного.
ifeq ($(strip $(DESTDIR)),)
	-update-desktop-database "$(DATADIR)/applications" 2>/dev/null
	-gtk-update-icon-cache -q -t -f "$(DATADIR)/icons/hicolor" 2>/dev/null
endif

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/fancontrol-gui \
	      $(DESTDIR)$(LIBEXECDIR)/fancontrol-helper \
	      $(DESTDIR)$(DATADIR)/applications/$(APP_ID).desktop \
	      $(DESTDIR)$(DATADIR)/polkit-1/actions/$(APP_ID).policy \
	      $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/$(APP_ID).svg \
	      $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/$(APP_ID)-hot.svg
	@for l in $(LANGS); do \
		rm -f $(DESTDIR)$(LOCALEDIR)/$$l/LC_MESSAGES/$(GETTEXT_PACKAGE).mo; done

clean:
	rm -rf $(BUILD)
