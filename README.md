# lavender-power

The power daemon of the Lavender desktop: a fork of KDE's Power Devil.

- Seeded from KDE Invent `plasma/powerdevil`, tag `v6.8.4`, commit `a6d85e0` (the `mytop-plasma` manifest pins `da5ca8269922`; both are 6.8.4). Upstream history and licences are kept. The unmodified source is the first commit of `develop`.
- Design and decisions: `mytop-project/tracker`, `coordination/design/lavender/power-management.md` (section 6) and `DECISIONS.md` TDY-010.
- Side by side with stock `powerdevil`: only uniquely named files are installed (`lavender-powerd`, `lavender-power.desktop`, the private directory `lib64/lavender-power`). It keeps the D-Bus names and `powerdevilrc` keys so the stock battery applet, Energy Saving page and brightness applet keep working.
- Own names (tracker #1013, Mech: forks namespace differently "even if they're the same code with only a single line changed"; shared Lavender and Lilac libraries are Rainbow): the core library is `librainbow-powerdevilcore.so.1`, its C++ namespace is `RainbowPowerDevil` and its classes outside that namespace carry a `Rainbow` prefix (public compile definitions in `daemon/CMakeLists.txt`, so the source stays as upstream). The action plugins are `rainbow_powerdevil_<name>action` in `plugins/rainbow-powerdevil/action`, loaded by absolute path, not through `QT_PLUGIN_PATH`. Each keeps its `X-KDE-PowerDevil-Action-ID`, which is the `powerdevilrc` key the stock settings page uses. CI fails if any library, symbol or plugin name matches stock `powerdevil` (carabiner's `packaging/check-kde-name-overlap.sh`).
- Changes from upstream: no KWin/libkscreen brightness detector; displays are read through Carabiner's read-only `GetDisplays`. Everything else follows upstream until changed here.
- Local builds are not used; CI builds the RPM.

The upstream README is kept as `README.upstream.md`.
