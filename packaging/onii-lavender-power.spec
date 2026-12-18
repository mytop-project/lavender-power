%{!?build_release:%global build_release 0}
Name:           onii-lavender-power
Version:        6.8.4
Release:        0.1.%{build_release}.unstable%{?dist}
Summary:        Power daemon of the Lavender desktop (fork of KDE Power Devil)
License:        GPL-2.0-only OR GPL-3.0-only AND LGPL-2.1-or-later AND CC0-1.0 AND BSD-3-Clause
URL:            https://github.com/mytop-project/lavender-power
Source0:        lavender-power-%{version}.tar.gz

# The build dependencies are those of the stock powerdevil package; CI installs
# them with "dnf builddep powerdevil" and builds with --nodeps.
BuildRequires:  gcc-c++
BuildRequires:  cmake
BuildRequires:  ninja-build
BuildRequires:  extra-cmake-modules

# Side by side with stock: the stock package keeps the settings pages, the
# applets, the KAuth helpers, polkit actions and translations.
Requires:       powerdevil = %{version}
Requires:       upower

%description
A fork of KDE Power Devil 6.8.4 for the Lavender desktop. Installs one daemon
(lavender-powerd) with a private core library and action plugins, and an
autostart entry that applies only to Lavender sessions. It keeps Power Devil's
D-Bus names and powerdevilrc keys, so the stock battery applet and Energy
Saving page work with it. Only one daemon owns org.kde.Solid.PowerManagement.

%prep
%autosetup -n lavender-power-%{version}

%build
%cmake -G Ninja -DBUILD_TESTING=OFF -DKDE_INSTALL_USE_QT_SYS_PATHS=ON \
    -DLAVENDER_DAEMON_ONLY=ON \
    -DLAVENDER_PRIVATE_LIBDIR=%{_libdir}/lavender-power \
    -DKDE_INSTALL_PLUGINDIR=%{_libdir}/lavender-power/plugins
%cmake_build

%install
%cmake_install
install -d %{buildroot}%{_sysconfdir}/xdg/autostart
sed -e 's|@LIBDIR@|%{_libdir}|g' -e 's|@LIBEXECDIR@|%{_libexecdir}|g' \
    packaging/lavender-power.desktop > %{buildroot}%{_sysconfdir}/xdg/autostart/lavender-power.desktop
desktop-file-validate %{buildroot}%{_sysconfdir}/xdg/autostart/lavender-power.desktop || true

%files
%license LICENSES/*
%doc README.md README.upstream.md
%{_libexecdir}/lavender-powerd
%{_libdir}/lavender-power/
%{_sysconfdir}/xdg/autostart/lavender-power.desktop
