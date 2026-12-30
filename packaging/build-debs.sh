#!/bin/sh
# build-debs.sh -- baut aus diesem Repository Debian-Pakete (.deb) für ein
# eigenes APT-Repository.
#
# Aufruf (im Wurzelverzeichnis des Repos oder von überall):
#   packaging/build-debs.sh [Optionen] [Programm ...]
#
# Optionen:
#   -o, --out DIR       Ausgabeordner (Vorgabe: ./debs)
#   -v, --version VER   Paketversion (Vorgabe: aus dem letzten Commit,
#                       z.B. 0.20261209.1856+git36f54d9)
#   -i, --ice2k DIR     ice2k-Quellbaum für Mauszeiger und /etc/skel-Vorlage
#                       in ice2k-logon (Vorgabe: ~/ice2k)
#   -r, --repo          zusätzlich Packages, Packages.gz und Release im
#                       Ausgabeordner erzeugen (einfaches "flat" Repository)
#   -k, --keep-old      ältere Versionen der gebauten Pakete im
#                       Ausgabeordner behalten (Vorgabe: löschen, damit
#                       "dpkg -i debs/*.deb" nur die neue Version findet)
#   -h, --help
#
# Ohne Programmnamen werden alle gebaut, dazu das Metapaket
# ice2k-server-tools, das alle anderen zieht.
#
# Pakete: ice2k-<programm> (Programm nach /usr/bin, ice2k-logon nach
# /usr/sbin samt LightDM-Einträgen, ice2k-plymouth als Plymouth-Theme). Die Abhängigkeiten von Bibliotheken
# ermittelt dpkg-shlibdeps, die Backends (samba, bind9 ...) stehen als
# "Recommends" drin. i2ksudo kommt aus ice2k selbst (/usr/local) und ist
# deshalb keine Paketabhängigkeit.
#
# Zum Bauen nötig: build-essential (bringt dpkg-dev), FOX (libfox-1.6-dev,
# von ice2k), libboost-json-dev (dhcpmgr, hvmgr), libvncserver-dev und
# libspice-client-glib-2.0-dev (hvmgr),
# libcups2-dev (printmgr), liblightdm-gobject-dev und pkgconf (ice2k-logon).
# Fehlt etwas, sagt das Skript es vor dem Bauen. Siehe packaging/README.md.

set -eu

ROOT=$(cd "$(dirname -- "$0")/.." && pwd)
OUT="$ROOT/debs"
VERSION=""
ICE2K="${HOME}/ice2k"
MAKE_REPO=0
KEEP_OLD=0
SELECTED=""

usage() { sed -n '2,/^$/s/^# \{0,1\}//p' "$0"; exit "${1:-0}"; }

while [ $# -gt 0 ]; do
	case "$1" in
		-o|--out) OUT=$2; shift 2 ;;
		-v|--version) VERSION=$2; shift 2 ;;
		-i|--ice2k) ICE2K=$2; shift 2 ;;
		-r|--repo) MAKE_REPO=1; shift ;;
		-k|--keep-old) KEEP_OLD=1; shift ;;
		-h|--help) usage 0 ;;
		-*) echo "Unbekannte Option: $1" >&2; usage 1 ;;
		*) SELECTED="$SELECTED $1"; shift ;;
	esac
done

# Vorab prüfen, ob alles zum Bauen da ist, und fehlende Pakete gesammelt
# nennen -- statt mitten im Bau abzubrechen.
selected_has() { [ -z "$SELECTED" ] && return 0; for s in $SELECTED; do [ "$s" = "$1" ] && return 0; done; return 1; }
MISSING=""
need() { MISSING="$MISSING $1"; }
command -v make >/dev/null && command -v g++ >/dev/null || need build-essential
command -v dpkg-shlibdeps >/dev/null || need dpkg-dev
# FOX braucht alles außer dem Plymouth-Theme
needs_fox=0
if [ -z "$SELECTED" ]; then needs_fox=1; else
	for s in $SELECTED; do case "$s" in plymouth|owa|wac|cli|adfs|ipamgr|rdgateway|servermgr|clustermgr|smbmgr|drbdmgr|sysvol) ;; *) needs_fox=1 ;; esac; done
fi
if [ "$needs_fox" = 1 ]; then
	command -v fox-config >/dev/null && command -v reswrap >/dev/null || need libfox-1.6-dev
fi
if selected_has dhcpmgr || selected_has hvmgr || selected_has cli; then
	[ -e /usr/include/boost/json.hpp ] || need libboost-json-dev
fi
if selected_has hvmgr; then
	[ -e /usr/include/rfb/rfbclient.h ] || need libvncserver-dev
	command -v pkg-config >/dev/null || need pkgconf
	[ -e /usr/include/spice-client-glib-2.0/spice-client.h ] || need libspice-client-glib-2.0-dev
fi
if selected_has printmgr; then
	[ -e /usr/include/cups/ppd.h ] || need libcups2-dev
fi
if selected_has logon; then
	command -v pkg-config >/dev/null || need pkgconf
	pkg-config --exists liblightdm-gobject-1 2>/dev/null || need liblightdm-gobject-dev
fi
if selected_has plymouth; then
	python3 -c 'import PIL' 2>/dev/null || need python3-pil
fi
if [ "$MAKE_REPO" = 1 ]; then
	command -v apt-ftparchive >/dev/null || need apt-utils
fi
if [ -n "$MISSING" ]; then
	echo "Zum Bauen fehlen Pakete. Bitte zuerst installieren:" >&2
	echo "  sudo apt install$MISSING" >&2
	exit 1
fi

if [ -z "$VERSION" ]; then
	if git -C "$ROOT" rev-parse HEAD >/dev/null 2>&1; then
		VERSION="0.$(git -C "$ROOT" log -1 --format=%cd --date=format:%Y%m%d.%H%M)+git$(git -C "$ROOT" rev-parse --short HEAD)"
	else
		VERSION="0.$(date +%Y%m%d.%H%M)"
	fi
fi
ARCH=$(dpkg --print-architecture)
MAINTAINER=$(git -C "$ROOT" config user.name 2>/dev/null || echo zwiebelchen)
MAINTAINER="$MAINTAINER <$(git -C "$ROOT" config user.email 2>/dev/null || echo zwiebelchen@users.noreply.github.com)>"
case "$MAINTAINER" in *Claude*|*anthropic*) MAINTAINER="zwiebelchen <zwiebelchen@users.noreply.github.com>" ;; esac

mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

# Programm | Paketbeschreibung | Recommends
PROGRAMS='
adfs|Verbunddienste mit Keycloak (LDAP, OIDC, SAML, MFA)|
ipamgr|Linux-Identitätsverwaltung mit FreeIPA (Benutzer, Gruppen, OTP, Setup und Trust)|x-terminal-emulator
clustermgr|Failover-Cluster-Verwaltung (Pacemaker und Corosync)|
smbmgr|Übergangspaket: SMB3 in der Computerverwaltung|ice2k-compmgmt
drbdmgr|Übergangspaket: Speicherreplikat in der Datenträgerverwaltung|ice2k-diskmgmt
certsrv|Zertifizierungsstelle (openssl-CA)|openssl
compmgmt|Computerverwaltung|samba, parted, fdisk, util-linux, lvm2, e2fsprogs, dosfstools, btrfs-progs
dcpromo|Assistent zum Installieren von Active Directory (Samba-AD-DC)|samba, winbind, libpam-winbind, libnss-winbind, bind9, ldap-utils, smbclient, ntpsec, ice2k-sysvol, python3-samba
dfs|Verteiltes Dateisystem (Samba msdfs, Active Directory, Replikation)|samba, python3-samba, syncthing
dhcpmgr|DHCP-Verwaltung (Kea)|kea-dhcp4-server
diskmgmt|Datenträgerverwaltung (Partitionen, LVM)|parted, fdisk, util-linux, lvm2, e2fsprogs, dosfstools, btrfs-progs
dnsmgr|DNS-Verwaltung (BIND9, AD-integrierte Zonen)|bind9, bind9-utils, samba-common-bin, python3-samba
domadmin|Active Directory-Domänen und -Vertrauensstellungen|samba, ldb-tools, ldap-utils, python3-samba, python3-markdown, patch
dsadmin|Active Directory-Benutzer und -Computer mit Gruppenrichtlinienobjekt-Editor|samba, ldb-tools, ldap-utils, python3-samba
dssite|Active Directory-Standorte und -Dienste|samba, ldb-tools, ldap-utils, ice2k-sysvol, python3-samba
sysvol|SYSVOL-Synchronisation vom PDC-Emulator|openssh-server
eventvwr|Ereignisanzeige (systemd-Journal)|
exadmin|Exchange System-Manager und Installations-Assistent (SMTP/POP3/IMAP4 über Postfix und Dovecot, Instant Messaging über Prosody)|prosody, lua-ldap, postfix, dovecot-imapd, dovecot-pop3d, dovecot-lmtpd, dovecot-ldap, dovecot-sieve, rspamd, ldap-utils, ldb-tools, openssl
perfmon|Systemmonitor (Leistungsindikatoren, Protokolle und Warnungen)|
inetmgr|Internetdienste-Manager (Websites von Apache, FTP-Sites von ProFTPD)|apache2, iproute2, openssl
fsrm|Ressourcen-Manager für Dateiserver (Kontingente, Dateiprüfung, Speicherberichte)|python3, samba, btrfs-progs, quota, e2fsprogs
ntbackup|Sicherung mit Zeitplan und Automatischer Systemwiederherstellung|python3, restic, rear, cifs-utils, btrfs-progs
gpmc|Gruppenrichtlinienverwaltung (Verknüpfungen, Berichte, Sicherungen)|samba, ldb-tools, ldap-utils
hvmgr|Hyper-V-Manager (virtuelle Computer mit QEMU/KVM oder Proxmox)|libvirt-daemon-system, libvirt-clients, qemu-system-x86, qemu-system-modules-spice, qemu-utils, ovmf, swtpm-tools, rsync, gstreamer1.0-pulseaudio
ias|Internetauthentifizierungsdienst (RADIUS mit FreeRADIUS)|freeradius, openssl, winbind, libpam-winbind, libnss-winbind
printmgr|Druckserver: Ordner "Drucker" und Druckverwaltung (CUPS und Samba)|cups, cups-client, cups-filters, samba, smbclient
remoteapp|RemoteApp-Manager (Einrichtung und Programme für weston-rail)|git, iproute2, ice2k-rdgateway
rdgateway|RD-Gateway und Connection Broker (rdpgw, OIDC, Farm)|docker.io, docker-compose
rras|Routing und RAS (nftables, WireGuard/OpenVPN/strongSwan)|iproute2, nftables, wireguard-tools, openssl
secpol|Sicherheitsrichtlinien (lokal, Domäne, Domänencontroller)|samba, ldb-tools, ldap-utils
services|Dienste (systemd)|
srvcfg|Konfiguration des Servers|ice2k-servermgr
servermgr|Server-Manager für Rollen und Features (lokale APT-Installation)|
termsvc|Terminaldienstekonfiguration (xrdp)|xrdp, xorgxrdp, libpam-winbind, libnss-winbind
tsadmin|Terminaldiensteverwaltung (Sitzungen von xrdp, RemoteApp, Konsole und SSH)|iproute2, xrdp
logon|Windows-2000-Anmeldung als LightDM-Greeter|icoutils, imagemagick, python3
plymouth|Windows-2000-Startbildschirm als Plymouth-Theme|plymouth-label
owa|Outlook Web Access 2000 (Weboberfläche für Mail, Kalender und Kontakte)|sogo, apache2, python3-dateutil
wac|Admin Center (Server im Browser verwalten, auf Cockpit)|openssh-client, ice2k-cli
cli|Gemeinsame Kommandozeilen- und Verwaltungs-Worker (auch für Admin Center)|
'

wanted() {
	[ -z "$SELECTED" ] && return 0
	for s in $SELECTED; do [ "$s" = "$1" ] && return 0; done
	return 1
}

# Bibliotheksabhängigkeiten eines Pakets über dpkg-shlibdeps (braucht ein
# debian/control im Arbeitsverzeichnis).
shlibdeps() {
	stage=$1
	d="$WORK/shlibs"
	rm -rf "$d"; mkdir -p "$d/debian"
	printf 'Source: ice2k\n\nPackage: ice2k\nArchitecture: any\n' > "$d/debian/control"
	bins=$(find "$stage" -type f -perm -u+x -exec sh -c '[ "$(head -c 4 "$1" | tail -c 3)" = ELF ]' _ {} \; -print)
	[ -n "$bins" ] || return 0
	(cd "$d" && dpkg-shlibdeps -O $bins 2>/dev/null) | sed -n 's/^shlibs:Depends=//p'
}

write_control() {
	stage=$1 pkg=$2 desc=$3 depends=$4 recommends=$5 arch=${6:-$ARCH}
	mkdir -p "$stage/DEBIAN"
	size=$(du -sk "$stage" | cut -f1)
	{
		echo "Package: $pkg"
		echo "Version: $VERSION"
		echo "Architecture: $arch"
		echo "Maintainer: $MAINTAINER"
		echo "Installed-Size: $size"
		[ -n "$depends" ] && echo "Depends: $depends"
		# Verbindung mit anderen Servern (common/remote)
		grep -rqs ICE2K_ASKPASS "$stage" && recommends="${recommends:+$recommends, }openssh-client"
		[ -n "$recommends" ] && echo "Recommends: $recommends"
		echo "Section: admin"
		echo "Priority: optional"
		echo "Homepage: https://github.com/zwiebelchen/dnsmgr"
		echo "Description: ice2k: $desc"
		echo " Nachbau des gleichnamigen Windows-2000-Server-Werkzeugs für ice2k"
		echo " (FOX-Toolkit). Root-Rechte holt sich das Programm über i2ksudo aus"
		echo " ice2k."
	} > "$stage/DEBIAN/control"
}

# Ein früheres "make install" liegt in /usr/local/bin und geht dem Paket vor:
# Dann startet weiter der alte Stand. Das Paket löscht dort nichts, sagt es aber.
warn_local() {
	[ -d "$1/usr/bin" ] || return 0
	names=$(ls "$1/usr/bin" | tr '\n' ' ')
	post="$1/DEBIAN/postinst"
	[ -e "$post" ] || printf '#!/bin/sh\nset -e\n' > "$post"
	{
		head -n 1 "$post"
		cat <<X
old=
for i in $names; do [ ! -e "/usr/local/bin/\$i" ] || old="\$old /usr/local/bin/\$i"; done
if [ "\$1" = configure ] && [ -n "\$old" ]; then
	echo "Achtung: Ältere Kopien gehen dem Paket vor, es startet weiter der alte Stand." >&2
	echo "Entfernen mit: sudo rm\$old" >&2
fi
X
		tail -n +2 "$post"
	} > "$post.new"
	mv "$post.new" "$post"
	chmod 755 "$post"
}

build_deb() {
	stage=$1 pkg=$2 arch=${3:-$ARCH}
	warn_local "$stage"
	deb="$OUT/${pkg}_${VERSION}_${arch}.deb"
	dpkg-deb --root-owner-group -Zxz --build "$stage" "$deb" >/dev/null
	echo "  -> $(basename "$deb")"
	# Ältere Versionen desselben Pakets entfernen ("_" begrenzt den Namen:
	# ice2k-dns_ trifft nicht ice2k-dnsmgr_).
	if [ "$KEEP_OLD" = 0 ]; then
		# (if statt "&&": unter "set -e" bräche eine falsche Bedingung als
		# letzter Befehl das ganze Skript ab)
		for old in "$OUT/${pkg}_"*.deb; do
			if [ -e "$old" ] && [ "$old" != "$deb" ]; then rm -f "$old"; fi
		done
	fi
}

BUILT=""

echo "$PROGRAMS" | while IFS='|' read -r prog desc recommends; do
	[ -n "$prog" ] || continue
	wanted "$prog" || continue
	echo "== $prog"
	case "$prog" in smbmgr|drbdmgr) ;; *) make -C "$ROOT/$prog" -s >/dev/null ;; esac
	stage="$WORK/stage-$prog"
	rm -rf "$stage"
	debarch=$ARCH

	if [ "$prog" = logon ]; then
		pkg=ice2k-logon
		# Installation über das Makefile, umgeleitet ins Paketverzeichnis.
		# Die /etc/skel-Vorlage kommt nach /usr/share/ice2k-logon/skel und
		# wird erst vom postinst nach /etc/skel kopiert (vorhandene Dateien
		# bleiben dort unangetastet).
		make -C "$ROOT/logon" -s install DESTDIR="$stage" PREFIX=/usr \
			ICE2K="$ICE2K" SKEL="$stage/usr/share/ice2k-logon/skel" >/dev/null
		install -D -m 644 "$ROOT/logon/50-ice2k-logon.conf" "$stage/etc/lightdm/lightdm.conf.d/50-ice2k-logon.conf"
		[ -d "$stage/usr/share/icons/standard-with-shadow" ] || \
			echo "  Hinweis: kein ice2k-Quellbaum unter $ICE2K -- ohne Mauszeiger und /etc/skel-Vorlage (--ice2k DIR)"
		deps=$(shlibdeps "$stage")
		write_control "$stage" "$pkg" "$desc" "${deps:+$deps, }lightdm, polkitd" "$recommends"
		# Konfigurationsdateien
		(cd "$stage" && find etc -type f | sed 's|^|/|') > "$stage/DEBIAN/conffiles"
		cp "$ROOT/packaging/ice2k-logon.postinst" "$stage/DEBIAN/postinst"
		cp "$ROOT/packaging/ice2k-logon.postrm" "$stage/DEBIAN/postrm"
		chmod 755 "$stage/DEBIAN/postinst" "$stage/DEBIAN/postrm"
	elif [ "$prog" = sysvol ]; then
		pkg=ice2k-sysvol
		debarch=all
		make -C "$ROOT/sysvol" -s install DESTDIR="$stage" PREFIX=/usr SYSTEMDDIR=/usr/lib/systemd/system >/dev/null
		install -D -m 644 "$ROOT/sysvol/README.md" "$stage/usr/share/doc/$pkg/README.md"
		write_control "$stage" "$pkg" "$desc" "python3, python3-tk, python3-samba, samba-common-bin, winbind, openssh-client, systemd" "$recommends" all
		sed -i '/^ Nachbau/,$d' "$stage/DEBIAN/control"
		echo " Einseitige SYSVOL-Synchronisation mit ACL-, SID- und Konfliktprüfung." >> "$stage/DEBIAN/control"
		for s in postinst prerm; do
			install -m 755 "$ROOT/packaging/$pkg.$s" "$stage/DEBIAN/$s"
		done
	elif [ "$prog" = drbdmgr ] || [ "$prog" = smbmgr ]; then
        # The old package is only a migration shim, not a program. Upgrading
        # removes old launchers/menu entries; CLI preserves old worker paths.
        pkg=ice2k-$prog
        debarch=all
        write_control "$stage" "$pkg" "$desc" "ice2k-cli (>= $VERSION)" "$recommends" all
        sed -i '/^ Nachbau/,$d' "$stage/DEBIAN/control"
        echo " Übergangspaket ohne eigenes Programm; kann nach dem Upgrade entfernt werden." >> "$stage/DEBIAN/control"
	elif [ "$prog" = clustermgr ]; then
		pkg=ice2k-clustermgr
		debarch=all
		make -C "$ROOT/clustermgr" -s install DESTDIR="$stage" PREFIX=/usr >/dev/null
		make -C "$ROOT/menu" -s install DESTDIR="$stage" PREFIX=/usr ONLY=clustermgr >/dev/null
		install -D -m 644 "$ROOT/clustermgr/README.md" "$stage/usr/share/doc/$pkg/README.md"
		write_control "$stage" "$pkg" "$desc" "python3, python3-tk, apt, dpkg, iproute2" "$recommends" all
		sed -i '/^ Nachbau/,$d' "$stage/DEBIAN/control"
		echo " Pilot für Clusterstatus, Knotenanlage, Standby und deaktivierte VIP-Ressourcen." >> "$stage/DEBIAN/control"
	elif [ "$prog" = servermgr ]; then
		pkg=ice2k-servermgr
		debarch=all
		make -C "$ROOT/servermgr" -s install DESTDIR="$stage" PREFIX=/usr >/dev/null
		make -C "$ROOT/menu" -s install DESTDIR="$stage" PREFIX=/usr ONLY=servermgr >/dev/null
		install -D -m 644 "$ROOT/servermgr/README.md" "$stage/usr/share/doc/$pkg/README.md"
		write_control "$stage" "$pkg" "$desc" "python3, python3-tk, apt, dpkg, bind9-dnsutils, openssh-client" "$recommends" all
		sed -i '/^ Nachbau/,$d' "$stage/DEBIAN/control"
		echo " Versionsabhängiger Rollenkatalog, Paketstatus, geprüfte APT-Pläne, IPAM." >> "$stage/DEBIAN/control"
	elif [ "$prog" = ipamgr ]; then
		pkg=ice2k-ipamgr
		debarch=all
		make -C "$ROOT/ipamgr" -s install DESTDIR="$stage" PREFIX=/usr >/dev/null
		make -C "$ROOT/menu" -s install DESTDIR="$stage" PREFIX=/usr ONLY=ipamgr >/dev/null
		install -D -m 644 "$ROOT/ipamgr/README.md" "$stage/usr/share/doc/$pkg/README.md"
		write_control "$stage" "$pkg" "$desc" "python3, python3-tk, python3-ipalib, python3-ipaclient, python3-gssapi, krb5-user, ca-certificates, openssh-client, iproute2" "$recommends" all
		sed -i '/^ Nachbau/,$d' "$stage/DEBIAN/control"
		echo " FreeIPA-Verwaltung über Kerberos/RPC; lokaler Podman-Assistent und SSH-Assistent für Trust." >> "$stage/DEBIAN/control"
	elif [ "$prog" = rdgateway ]; then
		pkg=ice2k-rdgateway
		debarch=all
		make -C "$ROOT/rdgateway" -s install DESTDIR="$stage" PREFIX=/usr >/dev/null
		make -C "$ROOT/menu" -s install DESTDIR="$stage" PREFIX=/usr ONLY=rdgateway >/dev/null
		install -D -m 644 "$ROOT/rdgateway/README.md" "$stage/usr/share/doc/$pkg/README.md"
		write_control "$stage" "$pkg" "$desc" "python3, python3-tk, python3-flask, python3-authlib, python3-requests, gunicorn, openssl, ca-certificates, openssh-client" "$recommends" all
		sed -i '/^ Nachbau/,$d' "$stage/DEBIAN/control"
		echo " Erstellt private rdpgw-Compose-Installationen und persistente Session-Host-Zuordnungen." >> "$stage/DEBIAN/control"
	elif [ "$prog" = adfs ]; then
		pkg=ice2k-adfs
		debarch=all
		make -C "$ROOT/adfs" -s install DESTDIR="$stage" PREFIX=/usr >/dev/null
		make -C "$ROOT/menu" -s install DESTDIR="$stage" PREFIX=/usr ONLY=adfs >/dev/null
		install -D -m 644 "$ROOT/adfs/README.md" "$stage/usr/share/doc/$pkg/README.md"
		install -m 644 "$ROOT/adfs/compose.yaml" "$ROOT/adfs/.env.example" "$stage/usr/share/doc/$pkg/"
		write_control "$stage" "$pkg" "$desc" "python3, python3-tk, openssl, ca-certificates, iproute2" "$recommends" all
		sed -i '/^ Nachbau/,$d' "$stage/DEBIAN/control"
		echo " Keycloak-Konsole für HTTPS/Admin-REST, MFA und lokale Docker-Compose-Einrichtung." >> "$stage/DEBIAN/control"
	elif [ "$prog" = owa ]; then
		pkg=ice2k-owa
		debarch=all
		# Python-Paket nach /usr/share/ice2k-owa; eingerichtet wird es von
		# exsetup (Komponente "Microsoft Outlook Web Access").
		make -C "$ROOT/owa" -s install DESTDIR="$stage" PREFIX=/usr >/dev/null
		install -D -m 644 "$ROOT/owa/README.md" "$stage/usr/share/doc/$pkg/README.md"
		write_control "$stage" "$pkg" "$desc" "python3, python3-flask, python3-waitress, python3-ldap3" "$recommends" all
		sed -i '/^ Nachbau/,$d' "$stage/DEBIAN/control"
		echo " Weboberfläche im Stil von Outlook Web Access aus Exchange 2000: Mail" >> "$stage/DEBIAN/control"
		echo " über IMAP/SMTP, Kalender und Kontakte über CalDAV/CardDAV (SOGo)," >> "$stage/DEBIAN/control"
		echo " globales Adressbuch aus dem Active Directory." >> "$stage/DEBIAN/control"
	elif [ "$prog" = cli ]; then
		pkg=ice2k-cli
		# Ohne Oberfläche: gehört auf jeden Server, den das Admin Center verwaltet
		make -C "$ROOT/cli" -s install DESTDIR="$stage" PREFIX=/usr >/dev/null
		strip --strip-unneeded "$stage"/usr/bin/* 2>/dev/null || true
		install -D -m 644 "$ROOT/cli/README.md" "$stage/usr/share/doc/$pkg/README.md"
		deps=$(shlibdeps "$stage")
		write_control "$stage" "$pkg" "$desc" "${deps:+$deps, }python3, apt, dpkg, iproute2, util-linux, kmod" "$recommends"
        sed -i "/^Description:/i Breaks: ice2k-smbmgr (<< $VERSION), ice2k-drbdmgr (<< $VERSION)\nReplaces: ice2k-smbmgr (<< $VERSION), ice2k-drbdmgr (<< $VERSION)" "$stage/DEBIAN/control"
        install -D -m 644 "$ROOT/common/haops/SMB.md" "$stage/usr/share/doc/$pkg/SMB.md"
        install -D -m 644 "$ROOT/common/haops/DRBD.md" "$stage/usr/share/doc/$pkg/DRBD.md"
		sed -i '/^ Nachbau/,$d' "$stage/DEBIAN/control"
		echo " Gemeinsame JSON-Kerne für DNS, DHCP, Hyper-V, SMB3 und DRBD. Braucht" >> "$stage/DEBIAN/control"
		echo " weder FOX noch einen Desktop." >> "$stage/DEBIAN/control"
	elif [ "$prog" = wac ]; then
		pkg=ice2k-wac
		debarch=all
		# Cockpit-Paket; eingeschaltet wird es mit "ice2k-wac-setup on"
		make -C "$ROOT/wac" -s install DESTDIR="$stage" PREFIX=/usr >/dev/null
		install -D -m 644 "$ROOT/wac/README.md" "$stage/usr/share/doc/$pkg/README.md"
		write_control "$stage" "$pkg" "$desc" "cockpit-ws (>= 239), cockpit-bridge, cockpit-system" "$recommends" all
		sed -i '/^ Nachbau/,$d' "$stage/DEBIAN/control"
		echo " Oberfläche im Stil des Windows Admin Center für Cockpit. Nach der" >> "$stage/DEBIAN/control"
		echo " Installation mit \"ice2k-wac-setup on\" einschalten." >> "$stage/DEBIAN/control"
		cp "$ROOT/packaging/$pkg.prerm" "$stage/DEBIAN/prerm"
		chmod 755 "$stage/DEBIAN/prerm"
	elif [ "$prog" = plymouth ]; then
		pkg=ice2k-plymouth
		debarch=all
		# Theme nach /usr/share/plymouth/themes/ice2k, theme-setup.sh samt
		# GRUB-Dateien nach /usr/lib/ice2k-plymouth
		make -C "$ROOT/plymouth" -s install DESTDIR="$stage" PREFIX=/usr >/dev/null
		install -D -m 644 "$ROOT/plymouth/README.md" "$stage/usr/share/doc/$pkg/README.md"
		write_control "$stage" "$pkg" "$desc" "plymouth" "$recommends" all
		sed -i '/^ Nachbau/,$d' "$stage/DEBIAN/control"
		echo " Startbildschirm von Windows 2000 (aus ntoskrnl.exe) mit drehendem" >> "$stage/DEBIAN/control"
		echo " Farbband und Fortschrittsbalken; richtet bei der Erstinstallation" >> "$stage/DEBIAN/control"
		echo " einen stillen Start ein (GRUB ohne Menü und Meldungen), setzt das" >> "$stage/DEBIAN/control"
		echo " Theme und baut das initramfs neu." >> "$stage/DEBIAN/control"
		for s in postinst prerm; do
			cp "$ROOT/packaging/$pkg.$s" "$stage/DEBIAN/$s"
			chmod 755 "$stage/DEBIAN/$s"
		done
	else
		pkg=ice2k-$prog
		install -D -m 755 "$ROOT/$prog/$prog" "$stage/usr/bin/$prog"
		strip --strip-unneeded "$stage/usr/bin/$prog" 2>/dev/null || true
		install -D -m 644 "$ROOT/$prog/README.md" "$stage/usr/share/doc/$pkg/README.md"
		# Startmenü: "Programme > Verwaltung" (ice2k) bzw. andere Menüs
		make -C "$ROOT/menu" -s install DESTDIR="$stage" PREFIX=/usr ONLY="$prog" >/dev/null
		if [ "$prog" = dcpromo ]; then
			# Startreihenfolge auf einem Domänencontroller (dcpromo/boot):
			# Skripte nach /usr/lib/ice2k, Drop-ins nach /usr/lib/systemd.
			make -C "$ROOT/dcpromo" -s install-boot DESTDIR="$stage" PREFIX=/usr \
				SYSTEMDDIR=/usr/lib/systemd/system >/dev/null
			make -C "$ROOT/dcpromo" -s install-demotion DESTDIR="$stage" PREFIX=/usr >/dev/null
		fi
		if [ "$prog" = domadmin ]; then
			make -C "$ROOT/domadmin" -s install-adlevels DESTDIR="$stage" PREFIX=/usr >/dev/null
		fi
		if [ "$prog" = dhcpmgr ]; then
			install -D -m 755 "$ROOT/dhcpmgr/keaops.py" "$stage/usr/lib/ice2k/dhcpmgr-keaops"
		fi
		if [ "$prog" = perfmon ]; then
			# Dienst für Protokolle und Warnungen
			install -D -m 755 "$ROOT/perfmon/perflogd" "$stage/usr/lib/ice2k/perflogd"
			strip --strip-unneeded "$stage/usr/lib/ice2k/perflogd" 2>/dev/null || true
		fi
		if [ "$prog" = ias ]; then
			# Gruppenprüfung, die FreeRADIUS aufruft
			install -D -m 755 "$ROOT/ias/ias-ingroup" "$stage/usr/lib/ice2k/ias-ingroup"
		fi
		if [ "$prog" = exadmin ]; then
			# Prosody-Modul für den MSN Messenger Service (Windows 2000)
			install -D -m 644 "$ROOT/exadmin/prosody/mod_msnp.lua" "$stage/usr/lib/prosody/modules/mod_msnp.lua"
			# Exchange 2000-Installations-Assistent (exsetup, /forestprep, /domainprep)
			install -D -m 755 "$ROOT/exadmin/exsetup" "$stage/usr/bin/exsetup"
			strip --strip-unneeded "$stage/usr/bin/exsetup" 2>/dev/null || true
		fi
		deps=$(shlibdeps "$stage")
        case "$prog" in
            dhcpmgr) deps="${deps:+$deps, }python3, apt, dpkg, openssl" ;;
            compmgmt|diskmgmt) deps="${deps:+$deps, }ice2k-cli (>= $VERSION), python3-tk" ;;
        esac
		write_control "$stage" "$pkg" "$desc" "$deps" "$recommends"
		for s in postinst postrm; do
			if [ -f "$ROOT/packaging/$pkg.$s" ]; then
				cp "$ROOT/packaging/$pkg.$s" "$stage/DEBIAN/$s"
				chmod 755 "$stage/DEBIAN/$s"
			fi
		done
	fi
	build_deb "$stage" "$pkg" "$debarch"
	case "$prog" in smbmgr|drbdmgr) ;; *) echo "$pkg" >> "$WORK/built" ;; esac
done

# Metapaket mit allen gebauten Programmen
if [ -z "$SELECTED" ] && [ -s "$WORK/built" ]; then
	echo "== ice2k-server-tools (Metapaket)"
	stage="$WORK/stage-meta"
	mkdir -p "$stage/usr/share/doc/ice2k-server-tools"
	cp "$ROOT/README.md" "$stage/usr/share/doc/ice2k-server-tools/README.md"
	# (>=, damit sich auch ein einzelnes Paket erneuern lässt, ohne dass apt das
	# Metapaket entfernen will)
	deps=$(sed "s/\$/ (>= $VERSION)/" "$WORK/built" | paste -sd, - | sed 's/,/, /g')
	write_control "$stage" ice2k-server-tools "alle Windows-2000-Server-Werkzeuge" "$deps" "" all
	sed -i '/^ Nachbau/,$d' "$stage/DEBIAN/control"
	echo " Metapaket: installiert alle Verwaltungsprogramme aus zwiebelchen/dnsmgr" >> "$stage/DEBIAN/control"
	echo " samt Anmeldebildschirm." >> "$stage/DEBIAN/control"
	build_deb "$stage" ice2k-server-tools all
fi

if [ "$MAKE_REPO" = 1 ]; then
	command -v dpkg-scanpackages >/dev/null || { echo "dpkg-scanpackages fehlt (dpkg-dev)" >&2; exit 1; }
	echo "== Repository-Index in $OUT"
	(cd "$OUT" && dpkg-scanpackages --multiversion . /dev/null 2>/dev/null > Packages && gzip -9kf Packages)
	if command -v apt-ftparchive >/dev/null; then
		(cd "$OUT" && apt-ftparchive -o APT::FTPArchive::Release::Origin=ice2k \
			-o APT::FTPArchive::Release::Label=ice2k release . > Release.tmp && mv Release.tmp Release)
		echo "  Packages, Packages.gz und Release erzeugt"
	else
		echo "  Packages und Packages.gz erzeugt (für Release: apt install apt-utils)"
	fi
fi

echo
echo "Fertig: $(ls "$OUT"/*.deb 2>/dev/null | wc -l) Paket(e) in $OUT (Version $VERSION)"
