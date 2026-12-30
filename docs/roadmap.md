# Roadmap: funktionale Serververwaltung bis Server 2025

Stand: 29.12.2026. Arbeitspaketnummern bleiben stabil; die tatsächliche
Bearbeitungsreihenfolge steht in der Prioritätenliste (keine Kalendertermine).
Ziel sind Linux-basierte, lokal administrierbare funktionale Alternativen
in ice2k/dnsmgr, nicht vollständige Windows-Protokoll-, Binär- oder
Funktionsgleichheit. Der Katalog im Servermanager ist von der tatsächlichen
Verfügbarkeit eines Dienstes zu unterscheiden. Vorhandene Funktionen nicht
blind neu implementieren; zuerst Ist-Stand und Tests prüfen. Jedes
abgeschlossene Paket erhält Tests, deutsches und englisches Handbuch,
aktualisierte PDFs und einen eigenen Commit. Integrationstests mit
realen Servern/Clients werden gesondert ausgewiesen.

## Aktuelle Prioritäten (vom Projektinhaber festgelegt)

Chronologische Versionszuordnung unten bleibt erhalten. Punkt 1 ist
implementiert und mit zwei Samba-Servern geprüft; Windows-Clients stehen aus.

| Prio | Nr. | Arbeitspaket | Praktischer Umfang / vorhandene Basis |
|---:|---:|---|---|
| 1 | 16 | RD-Gateway und Verbindungsbroker | Bestehendes RemoteApp/RAIL/Web Access erweitern; überprüfbares TLS, sichere Ziel-ACL, Sitzungsverzeichnis, Wiederverbindung, Farmen; native Windows-Clients testen. **Implementiert (Pilot):** rdgateway, OIDC, persistente Farm-Zuordnung, Drain, SSH-RAIL-Inventar; echte Windows-/RAIL-/Keycloak-Integration und native Broker-Redirection offen |
| 2 | 17 | Failover-Cluster-Verwaltung | Dienstspezifische HA, Keepalived für IP-Failover; Pacemaker/Corosync für Ressourcen und Fencing; vorhandene Proxmox-HA und native Dienstcluster nicht ersetzen. **Erweitert:** clustermgr (APT, 2–16 Knoten, QNetd/ffsplit, IPMI-Fencing, VIP/ausgewählte Dienste, Reihenfolge/Platzierung, Keepalived); Live-Tests und weitere Dienstprofile offen |
| 3 | 31 | SMB3 und Datei-HA | Samba 4.25+ (Debian 13 Backports), Verschlüsselung, Multichannel, CTDB + OCFS2/O2CB auf Shared Storage; alternativ Pacemaker/DRBD Single-Primary; CA/Persistent Handles ausschließlich als versionsgeprüfte Backend-Funktion. **Implementiert:** Computerverwaltung / Freigegebene Ordner, APT-Plan, validierte SMB3-Policy, Assistent für ausfallsichere Dateiserver (Samba 4.25, Persistent Handles, Witness, CTDB, OCFS2/O2CB mit flock-Helfer); offen: Abnahme mit echtem SAN und Windows |
| 4 | 32 | Container-Verwaltung | **Implementiert (Basis):** Admin Center, Engine-APT-Assistent, Docker/Podman Inventar/Erstellen/Start/Stopp/Logs, Images/Volumes/Netze, verwaltete Docker-Compose-Projekte; keine LXC-/Rootless-/Orchestrierungsverwaltung, Live-Abnahme offen |
| 5 | 34 | DRBD | Status, Synchronisation, Single-Primary, Quorum/Fencing, Cluster-Ressourcen; kein Dual-Primary  **Implementiert:** Datenträgerverwaltung / Speicherreplikat, Versions-/Quorum-Prüfung, lokale LV-Konfiguration, Metadaten, Secondary und deaktivierter Pacemaker-Clone; Initial-Sync, Mount-/Dienstkette und Live-Abnahme offen |
| 6 | 38 | Rolling Cluster Upgrades | **Implementiert (Basis):** clustermgr, lokaler Knoten, persistenter Standby, Quorum-/Drain-Prüfung, APT-Vorschau/Update, expliziter Reboot und Rejoin; kein Distributionsupgrade, automatische Fortsetzung oder Live-Abnahme |
| 7 | 39 | JIT/PAM | **Implementiert (lokaler Pilot):** Admin Center / lokale Benutzer, sudo-Aufgaben 5–120 Minuten, Prüfung, Genehmigung, Audit, Entzug; AD-TTL/Bastion-Forest, zentraler Workflow und Live-Abnahme offen |
| 8 | 40 | Admin Center | Vorhandenes Cockpit-basiertes WAC-Unterprojekt erweitern; gemeinsame APIs für Cluster, RemoteApp, Container, Speicher und Mehrserver-Administration  **Implementiert:** ausgewählter Server, Cluster/SMB-Worker mit Bestätigung, DRBD-Status, Docker/Podman Start/Stopp, Compose- und RD-Gateway/Broker-Inventar; echte Mehrserver-Abnahme offen |
| 9 | 41 | Storage Migration Service | **Implementiert (Linux/Samba-Pilot):** Admin Center / Dateifreigabe, SSH-rrsync-Lesezugriff, gepinnter Hostkey, Inventar/Vorschau, privates Staging, ACL/xattr/ID, Vergleich; kein automatischer Cutover/Windows-SMB, Live-Abnahme offen |
| 10 | 57 | NVMe/NVMe-oF und SAN | **Implementiert (Initiator-Basis):** Datenträgerverwaltung/Computerverwaltung, TCP/RDMA Discovery und Einzelverbindung, FC-Inventar, Kernel-Multipath/ANA und Health, Namespace-Schutz; WAC Inventar; keine TLS/DH-CHAP-Konfiguration, Persistenz, Array-Provisionierung, Live-Abnahme |

Die übrigen Pakete bleiben im Backlog, insbesondere Punkt 2
(CA-Enterprise-Vorlagen/Netzwerkanforderungen/AD-Veröffentlichung).
Die bestehende OpenSSL-CA genügt für einfache interne Ausstellung und
Sperrung; Enterprise Enrollment wird bei Bedarf nachgeholt. Sichere
TLS-Konfiguration für RemoteApp ist trotzdem Bestandteil von Punkt 16.

[English priority list](roadmap-priorities-en.md).

HA-Architektur, dienstspezifische Anforderungen und Abnahmekriterien:
[Deutsch](ha-plan-de.md) / [English](ha-plan-en.md).
Die Reihenfolge gilt für Nutzerfunktionen; notwendige kleine
Voraussetzungen aus zurückgestellten Paketen werden bei Bedarf
vorgezogen und ausdrücklich dokumentiert.

## Vorgezogene Ergänzung: Linux-Identität und MFA

- FreeIPA als separate Linux-Gesamtstruktur bzw. Kerberos-Realm, nicht als
  Ersatz für Samba AD oder als zusätzlicher DC. Neues Unterprojekt
  [ipamgr](../ipamgr/README.md): Kerberos/RPC-Verwaltung nativer IPA-Konten,
  Gruppen, Host-/HBAC-/sudo-/Trust-Inventar und kontrollierter OTP-Pilot;
  SSH-Einrichtungsassistent für dedizierte IPA-Server und Samba-initiierte,
  einseitige Forest-Trusts; echter IPA-/Samba-Integrationstest offen.
- Keycloak-MFA für AD-föderierte OIDC/SAML-Anwendungen implementiert
  (TOTP, WebAuthn oder alternativ; geprüfter Client-Flow, realer Login-Test offen).
  Windows-Domänenanmeldung ohne Smartcard: privacyIDEA-TOTP-Pilot in adfs
  mit HTTPS-API-Prüfung und Windows-Provider-Profilen; lokaler Container-Assistent
  für privacyIDEA 3.14 implementiert. Optionaler signatur-/hashgeprüfter MSI-Pilot
  über vorhandene GPMC-Startskripte implementiert; echter Container-/Windows-Test
  weiterhin offen. Kein automatischer GPO-Link/Filterzwang.
  Smartcard/PKINIT ausdrücklich zurückgestellt. Keine Behauptung, dass IPA
  Trust-OTP oder Keycloak allein Windows-Logon/SMB absichert. Geplante
  Prioritäten 16, 17, 31 usw. bleiben bestehen.

## 2000, 2003 und 2003 R2: Lücken schließen

| Nr. | Arbeitspaket | Stand |
|---:|---|---|
| 1 | Reguläre Herabstufung zusätzlicher DCs | Implementiert, dazu Austragen ausgefallener DCs, beides auch im Windows-2000-Modus; mit zwei Samba-Servern geprüft (30.12.2026), Windows-Clients offen |
| 2 | CA-Vorlagen, Netzwerkanforderungen, AD-Veröffentlichung | Teilweise; zurückgestellt |
| 3 | AD-Schema-Verwaltung | Schema-Inventar und OID-Suche in domadmin, native Upgrades bis 2019, kontrollierte Prep-Schritte; keine beliebigen Schema-Änderungen; Modelltests bestanden, Live-Abnahme offen |
| 4 | ADAM / LDAP-Instanzen | Geplant |
| 5 | DFS-Status, Zeitplanung, Topologie | Teilweise |
| 6 | FSRM-Ausnahmen, Benachrichtigungen, Berichte | Teilweise |
| 7 | AD-Wiederherstellung im Sicherungsassistenten | Implementiert: isolierter nativer Samba-Restore in ntbackup; produktive Umschaltung und Praxisprüfung offen |
| 8 | Netzwerkbereitstellung (PXE/iPXE) | Prüfen/ergänzen |
| 9 | Updateverwaltung über Uyuni | Geplant |

## 2008 und 2008 R2

| Nr. | Arbeitspaket |
|---:|---|
| 10 | RODC – dcpromo-Beitritt ab 2008 mit nativer Samba-Rollenprüfung, SYSVOL schreibgeschützt; dsadmin direkte PRP-Verwaltung auf schreibbarem DC; Modelltests bestanden, keine Vorabladung, RODC-Herabstufung oder Live-Abnahme |
| 11 | Fein abgestufte Kennwortrichtlinien (PSO) – in dsadmin ab 2008, native Samba-PSOs, Benutzer/globale Sicherheitsgruppen, wirksame Richtlinie, Rückleseprüfung; Modelltest bestanden, GUI-/AD-Anmeldetests offen |
| 12 | Gruppenrichtlinien-Einstellungen und RSoP |
| 13 | AD-Papierkorb, soweit Samba unterstützt |
| 14 | Einzelhost-MSA (ab 2008 R2) – lesendes Inventar in dsadmin; native Erstellung/Host-Verknüpfung nicht unterstützt durch Sambas service-account-CLI, offen |
| 15 | NPS/RADIUS mit EAP-TLS |
| 16 | RD-Gateway und Verbindungsbroker (RemoteApp erweitern) |
| 17 | Failover-Cluster-Verwaltung |
| 18 | Netzwerk-Lastverteilung |
| 19 | LUKS2-Verschlüsselung |
| 20 | VM-Live-Migration und HA (bestehende KVM/Proxmox-Infrastruktur) |

## 2012 und 2012 R2

| Nr. | Arbeitspaket |
|---:|---|
| 21 | IPAM (DNS/DHCP integrieren) – im Server-Manager: IPv4/v6, Kea-/DNS-Inventar, manuelle Adressen, CSV und Prüfhinweise; echte Integrationstests offen |
| 22 | DHCP HA und IPv6; IPv4-Ping-Check und HA-Pilot (Kea 3.x, Hot-Standby/Load-Balancing, gegenseitiges TLS, lokale Einrichtung und Wartung) implementiert; echter Zwei-Knoten-Test offen; IPv6-Zweig mit Kea-Installation, Scopes/PD, DUID, Optionen und Dienststeuerung implementiert, Praxisprüfung offen |
| 23 | Mehrserver-Servermanager |
| 24 | Speicherpools und Tiering |
| 25 | iSCSI-Target |
| 26 | Deduplizierung |
| 27 | Arbeitsordner / Dateisynchronisation |
| 28 | Web Application Proxy |
| 29 | Gruppengesteuerte Dienstkonten (gMSA) – native Verwaltung in dsadmin ab 2012 mit KDS-Ersteinrichtung, Anlegen, DNS-Name, Abrufberechtigungen, Löschen, Rückleseprüfung; Modelltest bestanden, GUI-/Dienstanmeldung offen |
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
| 54 | AD-Funktionsebenen und Schema: domadmin, lokale DC-Fähigkeit, Prep, DFL/FFL bis 2016 und Schema bis 2019 (Samba 4.25); Vorprüfung, Rückleseprüfung, Ein-Domänen-Gesamtstruktur mit schreibbaren DCs, keine 2025-Level oder Rückstufung; Live-Abnahme offen |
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
