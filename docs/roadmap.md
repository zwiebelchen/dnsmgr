# Roadmap: funktionale Serververwaltung bis Server 2025

Stand: 29.12.2026. Reihenfolge der Arbeitspakete (keine Kalendertermine).
Ziel sind Linux-basierte, lokal administrierbare funktionale Alternativen
in ice2k/dnsmgr, nicht vollständige Windows-Protokoll-, Binär- oder
Funktionsgleichheit. Der Katalog im Servermanager ist von der tatsächlichen
Verfügbarkeit eines Dienstes zu unterscheiden. Vorhandene Funktionen nicht
blind neu implementieren; zuerst Ist-Stand und Tests prüfen. Jedes
abgeschlossene Paket erhält Tests, deutsches und englisches Handbuch,
aktualisierte PDFs und einen eigenen Commit. Integrationstests mit
realen Servern/Clients werden gesondert ausgewiesen.

## 2000, 2003 und 2003 R2: Lücken schließen

| Nr. | Arbeitspaket | Stand |
|---:|---|---|
| 1 | Reguläre Herabstufung zusätzlicher DCs | Implementiert; echte Zwei-DC-Prüfung offen |
| 2 | CA-Vorlagen, Netzwerkanforderungen, AD-Veröffentlichung | Teilweise |
| 3 | AD-Schema-Verwaltung | Prüfen/ergänzen |
| 4 | ADAM / LDAP-Instanzen | Geplant |
| 5 | DFS-Status, Zeitplanung, Topologie | Teilweise |
| 6 | FSRM-Ausnahmen, Benachrichtigungen, Berichte | Teilweise |
| 7 | AD-Wiederherstellung im Sicherungsassistenten | Geplant |
| 8 | Netzwerkbereitstellung (PXE/iPXE) | Prüfen/ergänzen |
| 9 | Updateverwaltung über Uyuni | Geplant |

## 2008 und 2008 R2

| Nr. | Arbeitspaket |
|---:|---|
| 10 | RODC, soweit Samba unterstützt |
| 11 | Fein abgestufte Kennwortrichtlinien (PSO) |
| 12 | Gruppenrichtlinien-Einstellungen und RSoP |
| 13 | AD-Papierkorb, soweit Samba unterstützt |
| 14 | Managed Service Accounts |
| 15 | NPS/RADIUS mit EAP-TLS |
| 16 | RD-Gateway und Verbindungsbroker (RemoteApp erweitern) |
| 17 | Failover-Cluster-Verwaltung |
| 18 | Netzwerk-Lastverteilung |
| 19 | LUKS2-Verschlüsselung |
| 20 | VM-Live-Migration und HA (bestehende KVM/Proxmox-Infrastruktur) |

## 2012 und 2012 R2

| Nr. | Arbeitspaket |
|---:|---|
| 21 | IPAM (DNS/DHCP integrieren) |
| 22 | DHCP HA und IPv6 |
| 23 | Mehrserver-Servermanager |
| 24 | Speicherpools und Tiering |
| 25 | iSCSI-Target |
| 26 | Deduplizierung |
| 27 | Arbeitsordner / Dateisynchronisation |
| 28 | Web Application Proxy |
| 29 | Gruppengesteuerte Dienstkonten (gMSA), soweit unterstützt |
| 30 | AD-Claims und dynamische Zugriffssteuerung |
| 31 | SMB3-Verschlüsselung, Multichannel, Continuous Availability (Fähigkeit prüfen) |

## 2016

| Nr. | Arbeitspaket |
|---:|---|
| 32 | Container-Verwaltung |
| 33 | Ceph |
| 34 | DRBD |
| 35 | Software-defined Networking |
| 36 | Storage QoS |
| 37 | vTPM und VM-Sicherheit |
| 38 | Rolling Cluster Upgrades |
| 39 | JIT/PAM, privilegierte Administration |

## 2019

| Nr. | Arbeitspaket |
|---:|---|
| 40 | Webbasierte Serveradministration als funktionale Alternative zu WAC |
| 41 | Storage Migration |
| 42 | System Insights / Kapazitätsprognosen |
| 43 | HCI-Integration |
| 44 | SSH-Verwaltung |
| 45 | AppArmor/SELinux |
| 46 | Mehrserver-Monitoring |

## 2022

| Nr. | Arbeitspaket |
|---:|---|
| 47 | Secured-Core-Äquivalente und Host-Härtung |
| 48 | TLS 1.3 und Zertifikatsprüfung |
| 49 | DoH/DoT |
| 50 | SMB-Verschlüsselung und Kompression (Backend-Fähigkeiten) |
| 51 | SMB over QUIC nur bei belastbarer Backend-Unterstützung |
| 52 | Kernel-Livepatching (Distributionsfähigkeit) |
| 53 | Audit und Sicherheitsprotokolle |

## 2025

| Nr. | Arbeitspaket |
|---:|---|
| 54 | AD-Funktionsebenen und Schema gemäß Samba-Unterstützung |
| 55 | Delegated Managed Service Accounts (dMSA): Upstream-Fähigkeit prüfen |
| 56 | Aktuelle SMB-Sicherheit, QUIC sofern verfügbar |
| 57 | NVMe/NVMe-oF und SAN-Verwaltung |
| 58 | GPU-/VM-Verwaltung |
| 59 | eBPF und Performance-Diagnose |
| 60 | Paket-, Update- und Upgrade-Verwaltung |
| 61 | Einheitlicher Rollen-/Feature-Katalog und Verwaltung |
| 62 | Integrations-, Wiederherstellungs-, Mehrserver- und Client-Tests |

## Bewusste Nicht-Ziele

Keine PowerShell-Neuimplementierung (Bash und vorhandene PowerShell),
kein IIS (Apache/.NET), kein Hyper-V-Nachbau (KVM, QEMU, Proxmox), NAP
über Firewall/Zero Trust (z. B. Bergfried), kein BranchCache, keine
Weiterentwicklung von WINS, kein Microsoft-Lizenzmanagement, kein Azure
Arc und keine nachgebaute FRS-/DFS-R-Protokollimplementierung.
DFSR-unabhängige SYSVOL-Synchronisation ist als eigenständige Lösung
vorhanden. Keine Versprechen über noch nicht verfügbare Samba- oder
Kernel-Fähigkeiten. Bestehende Spezialprogramme weiterverwenden.

Server 2028 erst nach offiziellen, belastbaren Funktionsinformationen
einordnen.
