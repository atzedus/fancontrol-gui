# Спецификация RPM для fancontrol-gui: Fedora, RHEL и клоны (AlmaLinux, Rocky),
# openSUSE. Версия должна совпадать с VERSION в Makefile и с debian/changelog
# (это проверяет tests/run-tests.sh).
#
# Сборка вручную:
#   rpmbuild -bb --define "_sourcedir <каталог с архивом>" packaging/fancontrol-gui.spec
# где <архив> — fancontrol-gui-<версия>.tar.gz (packaging/build-release.sh).

# Отладочный пакет не собираем: для небольшой программы он не нужен.
%global debug_package %{nil}

Name:      fancontrol-gui
Version:   0.1.0
Release:   1%{?dist}
Summary:   Controls fan speeds from a temperature sensor
License:   MIT
URL:       https://github.com/atzedus/fancontrol-gui
Source0:   %{name}-%{version}.tar.gz

BuildRequires: gcc
BuildRequires: make
BuildRequires: pkg-config
BuildRequires: pkgconfig(gtk+-3.0)
BuildRequires: pkgconfig(xapp)
%if 0%{?suse_version}
# openSUSE: msgfmt лежит в gettext-runtime, библиотеки времени выполнения
# называются иначе, чем в Fedora.
BuildRequires: gettext-runtime
%else
BuildRequires: gettext
%endif

Requires:  polkit
Requires:  hicolor-icon-theme
# Библиотеки времени выполнения в каждом семействе называются по-своему
# (в openSUSE — libxapp1, на RHEL и клонах — xapps из EPEL, в Fedora — libxapp).
# Вложенные условия вместо «иначе-если»: rpm в openSUSE Leap 15.6 его ещё не знает.
%if 0%{?suse_version}
Requires:  libgtk-3-0
Requires:  libxapp1
%else
%if 0%{?rhel}
Requires:  gtk3
Requires:  xapps
%else
Requires:  gtk3
Requires:  libxapp
%endif
%endif

%description
A tray application that adjusts the fan speed of the computer according to
the temperature of a chosen hardware sensor. The speed follows a linear ramp
between a minimum and a maximum temperature, with a separate coefficient for
each fan, and never leaves the limits of the fan itself.

The interface runs as a regular user; writing to the hardware is done by a
small privileged helper that returns the fans to system control when the
program exits. A polkit policy installed with the package lets a local user
run the helper without a password, so the program can start at login. The
interface is in English or Russian, following the system language.

# Краткое описание на русском (Summary(lang): понимает не всякий rpm).
%description -l ru
Программа в трее регулирует обороты вентиляторов по температуре выбранного
аппаратного датчика. Обороты следуют линейному подъёму от минимальной до
максимальной температуры диапазона, с отдельным коэффициентом на каждый
вентилятор, и не выходят за пределы самого вентилятора.

Интерфейс работает от обычного пользователя; запись в аппаратуру выполняет
небольшой привилегированный помощник, который возвращает вентиляторы системе
при выходе программы. Политика polkit, устанавливаемая вместе с пакетом,
позволяет локальному пользователю запускать помощника без пароля, поэтому
программа может стартовать при входе в систему. Язык интерфейса — русский или
английский, по языку системы.

%prep
%setup -q

%build
%make_build

%install
# Помощник всегда ставится в /usr/libexec — этот путь записан и в политике
# polkit, поэтому не пользуемся %_libexecdir (на openSUSE он другой).
make install DESTDIR=%{buildroot}

%files
%license LICENSE
%doc README.md README.ru.md
%{_bindir}/fancontrol-gui
%{_prefix}/libexec/fancontrol-helper
%{_datadir}/applications/org.fancontrol.gui.desktop
%{_datadir}/icons/hicolor/scalable/apps/org.fancontrol.gui.svg
%{_datadir}/icons/hicolor/scalable/apps/org.fancontrol.gui-hot.svg
%{_datadir}/polkit-1/actions/org.fancontrol.gui.policy
%{_datadir}/locale/ru/LC_MESSAGES/fancontrol-gui.mo

%post
# Обновить кэш пунктов меню и значков (утилит может не быть — не ошибка).
# Одни и те же команды для всех систем: готовых макросов для этого
# в rpm openSUSE Leap 15.6 нет, а неизвестный макрос остался бы в сценарии текстом.
/usr/bin/update-desktop-database &>/dev/null || :
/usr/bin/gtk-update-icon-cache -q -t -f %{_datadir}/icons/hicolor &>/dev/null || :

%postun
/usr/bin/update-desktop-database &>/dev/null || :
/usr/bin/gtk-update-icon-cache -q -t -f %{_datadir}/icons/hicolor &>/dev/null || :

%changelog
* Mon Dec 28 2026 Roman A. Grigorovich <atz@mail.ru> - 0.1.0-1
- First public release: tray icon with the current temperature, settings
  window, a coefficient for each fan, passwordless autostart at login,
  English and Russian interface.
