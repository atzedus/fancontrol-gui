# fancontrol-gui — fan control for Linux Mint

**English** | [Русский](README.ru.md)

A graphical program that adjusts fan speed according to the temperature of a
sensor of your choice. It replaces the console
[fancontrol](https://github.com/atzedus/fancontrol) (Go) and does the same job,
but with a settings window and a tray icon. The interface is in English or
Russian, following the system language; the source comments are in Russian.

Written in **C with GTK3 and X-Apps** — the stack Cinnamon itself and Linux
Mint's own applications are written in (xed, xreader, mintUpdate…). The tray
icon uses `XAppStatusIcon`, the native Mint mechanism: it shows a label next to
the icon, a tooltip, and opens a menu on click.

## Features

- Tray icon in the bottom-right corner with the current temperature next to it
  (`74°C`).
- Clicking the icon opens a menu: temperature, the speed of each fan, pausing
  the control, settings, quit, and quit keeping the fan speeds as they are.
- The icon turns "hot" (orange) when the temperature reaches the maximum.
- Settings:
  - the temperature sensor, chosen from everything found in
    `/sys/class/hwmon` — a compact list with search by name and the current
    temperature;
  - minimum and maximum temperature and the **ramp start** — spin boxes;
  - the fan device;
  - the polling interval;
  - **a coefficient for each fan**, from 0 to 20 — how much to scale the
    calculated rise above the minimum (1.00 — as calculated, 1.20 — 20 %
    faster, 0.80 — slower; above 1.00 the fan reaches its maximum earlier);
  - whether to show the temperature next to the tray icon;
  - **autostart at login** — without a password prompt.
- Fan speed never leaves the fan's `fanN_min…fanN_max` range.
- Speed is raised as soon as the temperature goes up and is lowered smoothly,
  ignoring one-degree fluctuations of the readings.
- On exit (including a crash) the fans are returned to system control. The
  exception is *Quit, keeping fan speeds*.
- Settings are **saved automatically on every change** in
  `~/.config/fancontrol-gui/config.ini` and loaded on the next start: the
  program immediately works with the saved sensor, range, coefficients and
  interval — including when autostarted.

## How it works

Writing to `/sys/class/hwmon/.../fan1_output` requires root. To avoid running
the whole interface as root, the program consists of two parts:

```
fancontrol-gui  (as your user)                    tray icon, window, reading sensors,
   │                                              calculating fan speed
   │ stdin/stdout
   ▼
fancontrol-helper  (as root, via pkexec)          writing fanN_manual / fanN_output
```

- The helper is a small program with no libraries but libc. It accepts only
  the commands `ADD`, `MODE`, `SET`, `QUIT`, `KEEP`, clamps the speed to the
  fan's own limits and works only with paths inside `/sys`.
- When the GUI goes away (*Quit*, a signal, a crash, `kill -9`), the helper
  sees the closed pipe and returns the fans to system control. The only
  exception is after the `KEEP` command.
- **No password is asked**: the polkit policy installed with the program lets
  a local user start the helper without authentication. This is what makes
  autostart possible.
- If someone else resets the fan mode (another program, resuming from sleep),
  the helper re-checks manual mode before every write and re-enables it.

## Installing from a package

Ready-made packages are on the [releases page](https://github.com/atzedus/fancontrol-gui/releases):

- `fancontrol-gui_<version>_amd64.deb` — Linux Mint 21+, Ubuntu 22.04+,
  Debian 12+:

  ```bash
  sudo apt install ./fancontrol-gui_0.1.0_amd64.deb
  ```

- `fancontrol-gui-<version>-1.x86_64.rpm` — Fedora, RHEL 9+ and its clones
  (AlmaLinux, Rocky). On RHEL clones enable EPEL first (`sudo dnf install
  epel-release`): the X-Apps library lives there.

  ```bash
  sudo dnf install ./fancontrol-gui-0.1.0-1.x86_64.rpm
  ```

- `fancontrol-gui-<version>-1.opensuse.x86_64.rpm` — openSUSE Leap 15.6+
  and Tumbleweed:

  ```bash
  sudo zypper install --allow-unsigned-rpm ./fancontrol-gui-0.1.0-1.opensuse.x86_64.rpm
  ```

  The package is not signed, so without that option zypper asks whether to
  continue — answer yes.

- `fancontrol-gui-<version>.tar.gz` — the sources, for other distributions:
  build them with `./build.sh install` (see below).
- `SHA256SUMS` — checksums of all the files (`sha256sum -c SHA256SUMS`).

Each package is built on the oldest supported system of its family, so it
runs on every newer release: the `.deb` on Ubuntu 22.04, the Fedora/RHEL
`.rpm` on Rocky Linux 9, the openSUSE `.rpm` on Leap 15.6. Before a release
every package is installed in containers of Ubuntu 22.04, Ubuntu 24.04,
Debian 12, Rocky Linux 9, Fedora and openSUSE Leap, and the self-tests are
run there. 64-bit x86 only.

Problems with a package are best reported together with the output of
`dpkg -L fancontrol-gui` (or `rpm -ql fancontrol-gui`) and your distribution
version.

## Requirements

- Linux Mint 21 or newer (Cinnamon, MATE or XFCE), or a compatible
  distribution.
- To build: `build-essential pkg-config libgtk-3-dev libxapp-dev gettext`.
- Already part of Mint: `libxapp1`, `polkitd`/`pkexec`.

## Building and installing

One script does everything:

```bash
cd fancontrol-gui
./build.sh            # checks the dependencies (installs missing ones via apt)
                      # and builds build/fancontrol-gui and build/fancontrol-helper
./build.sh install    # builds and installs system-wide (needs sudo)
./build.sh test       # builds and runs the self-tests (works while the program is running);
                      # they also check that the translation is complete
./build.sh run        # builds and runs without installing
./build.sh uninstall  # removes it from the system
./build.sh clean      # removes build/
```

To install elsewhere: `PREFIX=/usr/local ./build.sh install`.

The same by hand:

```bash
sudo apt install build-essential pkg-config libgtk-3-dev libxapp-dev gettext
make                  # builds into build/
sudo make install     # /usr/bin/fancontrol-gui, /usr/libexec/fancontrol-helper,
                      # icons, menu entry, polkit policy, translations
make check            # self-tests
sudo make uninstall
```

Project files:

```
src/main.c                    the application: tray icon, menu, control loop
src/settings_ui.c             settings window
src/hwmon.c                   finding and reading sensors in /sys/class/hwmon
src/control.c                 fan speed calculation (curve + coefficient)
src/config.c                  reading and writing settings
src/autostart.c               autostart at login (~/.config/autostart)
src/helper_client.c           starting the helper and talking to it
src/i18n.c                    where the translation is looked up
src/helper/fancontrol-helper.c  the privileged helper
po/fancontrol-gui.pot         the list of all translatable strings
po/ru.po                      the Russian translation
data/                         icons, menu entry, polkit policy
debian/                       the Debian package (.deb)
packaging/                    the RPM spec and the release build script
.github/workflows/            tests and releases on GitHub
tests/                        self-tests
```

## Making a release

1. Set the new version in three places: `VERSION` in `Makefile`, a new entry
   on top of `debian/changelog`, and `Version:` plus `%changelog` in
   `packaging/fancontrol-gui.spec`. `./build.sh test` fails if they differ.
2. Tag the commit and push:

   ```bash
   git tag v0.2.0 && git push && git push --tags
   ```

3. GitHub Actions builds the packages, installs and tests each of them in
   containers of the target systems, and attaches them to the release — see
   `.github/workflows/release.yml`. If a check fails, the release is not
   created and GitHub sends a mail.

To try the packaging locally before a release (needs Docker): `./packaging/build-release.sh --test`.
The files land in `dist/`.

## Running

From the menu — *Fan control* under *Preferences* (the names are translated
along with the interface) — or from a terminal:

```bash
fancontrol-gui                 # settings window + tray icon
fancontrol-gui --hidden        # straight into the tray (this is how autostart runs it)
fancontrol-gui --dry-run       # only show values, write nothing
```

No password is asked. Starting it again just opens the window of the already
running instance. Closing the window hides it into the tray; to stop the
program, choose *Quit* in the tray menu.

### Without installing

`./build.sh run` runs the program straight from `build/`. Control then only
works after entering the administrator password: the polkit policy only
reaches the system on installation. Install the program to use it without a
password.

## Using it

1. **Temperature sensor** — click the field: a compact list of all sensors
   opens below it (at most ten rows, the rest scrolls), each with its current
   temperature. Start typing to narrow the list (`edge`, `TC0P`,
   case-insensitive); click a row to choose it, or press Enter for the first
   match. The list always opens on the current sensor. A dash instead of a
   temperature means the sensor cannot be read (applesmc has "empty" sensors
   like that). Run some load and watch which sensor heats up.
2. **Temperature range** and **ramp start**: while the temperature is not
   above the ramp start, the fans run at their minimum; above it they ramp up
   linearly and reach the maximum at the maximum temperature of the range.
   The ramp start is set as a share of the range (30 % by default — 61 °C for
   50…85 °C), and the resulting temperature is shown next to it. That is why
   it needs no adjusting when you change the minimum or maximum: the curve
   simply follows the range. 0 % — the ramp starts right at the minimum,
   100 % — minimum all the way up to the maximum. A degree costs the same
   along the whole ramp, so the fans do not jump to full speed from a single
   degree right at the limit.
3. **Coefficient** for each fan, from 0 to 20: multiplies the calculated rise
   above the minimum, never leaving the fan's limits. 1.00 is the curve as
   calculated. Above 1.00 the fan runs ahead of the curve and reaches its
   maximum earlier — at 2.00 halfway along the ramp, at 4.00 after a quarter
   of it, at 20 practically right at the ramp start. Below 1.00 it lags
   behind the curve, and at 0.00 it stays at its minimum all the time.

Fan speed does not twitch with every fluctuation of the readings: the program
responds to warming immediately, but lowers the speed only when the
temperature has fallen 2 °C below the value the speeds were calculated for —
and smoothly: the full travel of a fan takes at least a minute.

The tray menu has a *Control the fans* check item — unchecking it returns the
fans to system control without closing the program (handy for comparing with
the stock control).

***Quit, keeping fan speeds*** is like *Quit*, but the fans stay in manual mode at their current speeds. After that
nothing watches the temperature: the fans will not speed up when it gets
hotter. Control returns the next time you start the program. The item is only
available while control is on, and it asks for confirmation.

## Autostart at login

Tick **Start the program automatically** in the settings window. It creates
`~/.config/autostart/org.fancontrol.gui.desktop` (the same mechanism as
*Startup Applications*), and after login the program appears in the tray by
itself and starts controlling the fans. The window is not shown.

If the helper fails to start at autostart (services not ready yet), the
program retries a few times and then shows a notification — the window does
not pop up. The tray icon is there in any case; the settings with the
*Retry connection* button open from it.

## Languages

The texts in the code are English: that is the default language and the
fallback when there is no translation. The Russian translation is installed
as `/usr/share/locale/ru/LC_MESSAGES/fancontrol-gui.mo` and is used when the
system language is Russian; without installation it is taken from
`build/locale`. The menu entry, the polkit dialog and the messages of the
helper are translated too.

To add a language, copy `po/fancontrol-gui.pot` to `po/<lang>.po` (for
example `po/de.po`), fill in the header (`Language`, `Plural-Forms`) and the
`msgstr` lines, then build and install — `make` compiles every `po/*.po`.
After changing the texts in the code, update the list of strings and merge it
into the translation:

```bash
make pot && msgmerge -U po/ru.po po/fancontrol-gui.pot
```

`./build.sh test` fails if a string in the code has no Russian translation or
a translation breaks a format specifier.

## Files

- Settings: `~/.config/fancontrol-gui/config.ini`. The program writes it on
  every change and on exit, so edit the file by hand only while the program is
  closed. Coefficients are stored in the group `[FanCoef]` as `fan1=1.25`; a
  typo in a coefficient is harmless — 1.0 is used. The ramp start is
  `RampPercent` (a share of the range, in percent) in the group `[Control]`;
  if it is missing, 30 % is used.
- Autostart: `~/.config/autostart/org.fancontrol.gui.desktop`.
- Installed: `/usr/bin/fancontrol-gui`,
  `/usr/libexec/fancontrol-helper`,
  `/usr/share/applications/org.fancontrol.gui.desktop`,
  `/usr/share/polkit-1/actions/org.fancontrol.gui.policy`,
  `/usr/share/icons/hicolor/scalable/apps/org.fancontrol.gui*.svg`,
  `/usr/share/locale/ru/LC_MESSAGES/fancontrol-gui.mo` (the Russian translation).

## Permissions and security

- The helper does nothing beyond writing `fanN_manual` and `fanN_output` for
  the registered fans, and clamps the speed to their own limits.
- No password is asked because `org.fancontrol.gui.policy` says `yes` for the
  local session. That means any program running as your user at this computer
  can change fan speeds through the helper — at most, it can spin the fans up
  to their maximum or down to their minimum.
- Without a local session (over ssh, for example) the administrator password
  is still required.
- If you do want the password, put
  `<allow_active>auth_admin_keep</allow_active>` back into the policy (and the
  same for `allow_inactive`), but then autostart without a dialog will not
  work.
- If the fan attributes are already writable by your user (a udev rule), the
  helper starts directly, without pkexec at all.

## Moving from the old fancontrol

Two controllers must not run at the same time. Before starting the new one,
stop the old one (`sudo pkill -f 'fancontrol/fancontrol'`) and untick its
entry (`FANControl`) in *Startup Applications*. The default range is 50…85 °C
with the ramp starting at 61 °C. Until there is a settings file of our own,
the old program's variables `FANCONTROL_MIN_TEMP` and `FANCONTROL_MAX_TEMP`
replace the bounds of the range.

## If something goes wrong

- **No tray icon.** Run from a terminal with `G_MESSAGES_DEBUG=fancontrol`:
  the line `tray icon: …` shows whether the panel applet has seen the program.
  Without installation the icon is taken from the source directory.
- **Asks for a password.** The polkit policy is missing or outdated — run
  `sudo ./build.sh install`.
- **Could not get permissions.** Press *Retry connection* in the settings
  window, or check that `/usr/libexec/fancontrol-helper` is in place.
- **The fans did not return to system control** after a failure — start the
  program again (it returns them on exit) or reboot. If you quit keeping the
  fan speeds, start the program and quit with the usual *Quit*.
- **Temperature sensor unavailable** — if the sensor cannot be read for
  several ticks in a row, the program hands the fans back to the system until
  it reappears.
- **The interface is in the wrong language.** It follows the system language
  (`LANGUAGE`, `LANG`); when there is no translation for it, the program is in
  English. After `make install` the translation must be in
  `/usr/share/locale/<lang>/LC_MESSAGES/fancontrol-gui.mo`.

## Differences from the original program

- The same: speeds in RPM, the `fanN_min…fanN_max` limits, returning to system
  control on exit.
- Different: instead of the cubic curve — minimum up to the ramp start and a
  linear ramp after it; speeds are smoothed (hysteresis and a gradual
  descent).
- New: settings window, tray, passwordless autostart, any sensor and fan
  device, coefficients per fan, pausing, quitting with fixed fan speeds,
  saving settings, English and Russian interface, the GUI runs as a regular
  user.
- Fans with PWM control (`pwm1` instead of `fanN_output`) are not supported —
  same as in the original program.

## License

MIT — see [LICENSE](LICENSE).
