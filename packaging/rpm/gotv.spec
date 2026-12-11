Name:           gotv
Version:        0.9.37
Release:        1%{?dist}
Summary:        Vietnamese Telex/VNI input method for IBus

License:        MIT
URL:            https://github.com/isthaison/gotv
Source0:        %{url}/archive/refs/tags/v%{version}.tar.gz

BuildRequires:  gcc
BuildRequires:  make
BuildRequires:  pkgconfig(gio-2.0)
BuildRequires:  pkgconfig(ibus-1.0)
BuildRequires:  pkgconfig(gtk+-3.0)
BuildRequires:  pkgconfig(ayatana-appindicator3-0.1)
BuildRequires:  librsvg2-tools
BuildRequires:  desktop-file-utils

Requires:       glib2%{?_isa}
Requires:       gtk3%{?_isa}
Requires:       libayatana-appindicator-gtk3%{?_isa}
Requires:       ibus-libs%{?_isa}
Recommends:     ibus

%description
GoTV is an open-source Vietnamese input method (Telex/VNI) built on a
shared, standalone C core. This package installs the IBus engine, the GTK
settings/indicator app and the offline dictionary data.

%prep
%autosetup -n gotv-%{version}

%build
%make_build

%check
%make_build test

%install
DESTDIR=%{buildroot} GTV_SKIP_FCITX5=1 bash ./gtv.sh install
rm -rf %{buildroot}/usr/local

%post
gtk-update-icon-cache -f -t /usr/share/icons/hicolor &>/dev/null || :
update-desktop-database /usr/share/applications &>/dev/null || :

%postun
gtk-update-icon-cache -f -t /usr/share/icons/hicolor &>/dev/null || :
update-desktop-database /usr/share/applications &>/dev/null || :

%files
%license LICENSE
%doc README.md CHANGELOG.md
%{_libexecdir}/ibus-engine-gotv
%{_libexecdir}/ibus-setup-gotv
%{_bindir}/gotv
%{_bindir}/gotv-demo
%{_datadir}/ibus/component/gotv.xml
%{_datadir}/metainfo/gotv.metainfo.xml
%{_datadir}/applications/gotv.desktop
%{_sysconfdir}/xdg/autostart/gotv.desktop
%{_datadir}/gotv
%{_datadir}/icons/hicolor/scalable/apps/gotv.svg
%{_datadir}/icons/hicolor/scalable/apps/gotv-telex.svg
%{_datadir}/icons/hicolor/scalable/apps/gotv-vni.svg
%{_datadir}/icons/hicolor/*/apps/gotv*.png
%{_datadir}/gnome-shell/extensions/gotv-focus@isthaison.github.io

%changelog
* Sat Nov 28 2026 GoTV contributors <https://github.com/isthaison/gotv> - 0.9.34-1
- Release 0.9.34
