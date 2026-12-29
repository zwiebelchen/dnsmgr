# rras -- Routing und RAS

Nachbau des Snap-Ins "Routing und RAS" von Windows 2000 Server.

## Aufbau

Wie im Original: links der Baum mit "Routing und RAS", darunter
"Serverstatus" und der lokale Server, rechts der Startbildschirm bzw.
die Serverstatusliste mit den Spalten Servername, Servertyp, Status,
Verwendete Ports, Ports gesamt und Betriebszeit. Das Kontextmenü des
Servers bietet "Routing und RAS konfigurieren und aktivieren",
"Routing und RAS deaktivieren" (jeweils nur das gerade Sinnvolle),
Aktualisieren und Eigenschaften.

## Was umgesetzt ist

- **Konfigurieren und aktivieren**: Der Dialog bietet dieselben
  Serverrollen wie der Assistent des Originals. Umgesetzt sind
  "Internetverbindungsserver", "VPN-Server", "Netzwerkrouter" und "Manuell konfigurierter Server" -- alle schalten
  die IP-Weiterleitung des Kernels ein, sofort per
  `sysctl -w net.ipv4.ip_forward=1` und dauerhaft über
  `/etc/sysctl.d/99-ice2k-rras.conf`.
- **Deaktivieren** schaltet sie wieder ab.
- **Eigenschaften**, Reiter "Allgemein": Router an/aus sowie "Nur
  lokales Netzwerk (LAN-Routing)" bzw. "LAN- und Einwählrouting".
- **Serverstatus**: Servername, Betriebssystem als Servertyp und der
  Status ("Gestartet" bzw. "Beendet (nicht konfiguriert)").
- **Knoten unterhalb des Servers**, sobald Routing und RAS aktiv ist:
  - *Routingschnittstellen*: die Netzwerkschnittstellen des Servers mit
    Typ, Status und Verbindungsstatus (aus `ip link`)
  - *Ports*: noch leer -- Einwähl- und VPN-Anschlüsse fehlen
  - *IP-Routing → Allgemein*: Schnittstellen mit IP-Adresse,
    Verwaltungs- und Betriebsstatus (aus `ip addr`)
  - *IP-Routing → Statische Routen*: die Routingtabelle (aus
    `ip route`), Rechtsklick legt eine Route an oder löscht sie
- **VPN-Server**: Die Rolle "VPN-Server" des Assistenten fragt danach,
  welcher Dienst die Aufgabe übernimmt -- Windows 2000 hat hier PPTP und
  L2TP/IPSec. Alle drei Dienste werden vollständig eingerichtet; das
  Kontrollkästchen "Fehlende Zertifikate und Schlüssel anlegen" steuert
  bei OpenVPN und strongSwan, ob eine eigene Zertifizierungsstelle
  entsteht (bei WireGuard entfällt es, dort genügen Schlüsselpaare):
  - *WireGuard*: wird vollständig eingerichtet -- Schlüsselpaar erzeugt,
    `/etc/wireguard/<Name>.conf` geschrieben, `wg-quick@<Name>` aktiviert;
    der öffentliche Schlüssel des Servers wird angezeigt. Clients werden
    als `[Peer]`-Abschnitte ergänzt.
  - *OpenVPN*: schreibt `/etc/openvpn/server/<Name>.conf` und legt mit
    `openssl` eine eigene Zertifizierungsstelle an: CA und Serverzertifikat unter
    `/etc/openvpn/server/pki`, die Serverdateien zusätzlich dort, wo die
    Konfiguration sie erwartet. Statt einer Diffie-Hellman-Datei steht
    `dh none` in der Konfiguration (OpenVPN 2.4+ handelt ECDHE aus).
  - *strongSwan*: schreibt `/etc/swanctl/conf.d/<Name>.conf` (IKEv2 mit
    Adresspool), legt auf Wunsch CA und Serverzertifikat unter
    `/etc/swanctl/x509ca`, `/etc/swanctl/x509` und `/etc/swanctl/private`
    an (mit dem Servernamen als alternativem Antragstellernamen, sonst
    lehnen viele Clients ab) und startet den Dienst. Benutzer kommen über
    "RAS-Clients" dazu.
  - Der Knoten *Ports* zeigt den eingerichteten Dienst mit seinem Zustand
    und bei WireGuard zusätzlich die Peers.
  - Nach der Einrichtung fragt die Konsole, ob die benötigten Ports in
    der Firewall geöffnet werden sollen: UDP 51820 (WireGuard), UDP 1194
    (OpenVPN) bzw. UDP 500, UDP 4500 und das Protokoll ESP (strongSwan).
    Die Freigaben stehen in `/etc/ice2k/rras-vpnports` und landen im
    selben nftables-Regelwerk wie die Paketfilter -- die Unit lädt sie
    beim Systemstart mit.
  - Der Knoten *RAS-Clients* verwaltet die Gegenstellen: Rechtsklick legt
    einen Client an, exportiert ihn oder löscht ihn.
    - *WireGuard*: erzeugt ein Schlüsselpaar, vergibt die nächste freie
      Adresse aus dem VPN-Netz, trägt den Peer in die Serverkonfiguration
      ein (und sofort per `wg set`) und zeigt die fertige
      Clientkonfiguration zum Speichern.
    - *OpenVPN*: erzeugt Schlüssel und Zertifikat des Clients und zeigt
      eine fertige `.ovpn`-Datei mit eingebettetem CA, Zertifikat und
      Schlüssel.
    - *strongSwan*: legt einen EAP-Benutzer mit Kennwort in
      `/etc/swanctl/conf.d/ice2k-users.conf` an und lädt die Zugangsdaten
      neu.
  - *Angaben für Clients...*: öffentliche Adresse, Netze, DNS-Server und
    Domäne für alle neuen Clientkonfigurationen (Zusatz, gespeichert in
    `rras.conf`). Netze, DNS und Domäne schlägt das Programm vor. Bei
    strongSwan erscheint nur die Adresse; DNS bekommt der Client dort noch
    nicht mitgeteilt. Kern mit Test: `vpnclient.h`.
  - **Exportieren** über das Kontextmenü: "Konfiguration exportieren..."
    baut für OpenVPN die vollständige `.ovpn`-Datei aus den gespeicherten
    Dateien neu auf, für WireGuard eine Vorlage mit Serverschlüssel und
    Adresse (der private Schlüssel des Clients wird auf dem Server nicht
    gespeichert) und für strongSwan die Angaben für die Verbindung. Dazu
    "CA-Zertifikat exportieren..." und "Serverzertifikat exportieren..."
    bei OpenVPN und strongSwan; beides lässt sich direkt in eine Datei
    speichern.
- **Paketfilter** je Schnittstelle (Rechtsklick auf eine Schnittstelle →
  "Eingabefilter..." / "Ausgabefilter..."), Dialoge nach `rtrfiltr.dll`:
  "Alle Pakete empfangen/übertragen, mit Ausnahme..." bzw. "Alle Pakete
  verwerfen, mit Ausnahme...", darunter die Filterliste mit
  Quelladresse/-maske, Zieladresse/-maske, Protokoll und Ports. Die
  Filter stehen in `/etc/ice2k/rras-filters`; daraus entsteht
  `/etc/ice2k/rras-filter.nft` (Tabelle `inet ice2k_rras`), das mit
  `nft -f` geladen wird.
- **Netzwerkadressübersetzung (NAT)**, ab 2003 "NAT/Basisfirewall": Knoten
  unter *IP-Routing*. Schnittstellen sind privat, öffentlich (`masquerade`)
  oder nur durch die Basisfirewall geschützt. "Dienste und Ports" leitet Ports
  oder Bereiche an Computer im privaten Netz weiter oder öffnet sie in der
  Basisfirewall. Unverlangte Pakete aus dem Internet ins private Netz werden
  verworfen. Einstellungen in `/etc/ice2k/rras-nat`, daraus
  `/etc/ice2k/rras-nat.nft` (eigene Tabelle `inet ice2k_nat`). "Zuordnungen
  anzeigen..." liest `conntrack -L`. Verwirft ein anderes Regelwerk (Docker,
  ufw) die Weiterleitung, sagt das Programm es. Kern mit Test: `natcore.h`,
  `test_nat.cpp`; geprüft mit echten Paketen zwischen Netzwerk-Namensräumen,
  IPv6-Regeln nur geladen, nicht mit Paketen geprüft.
  - **Öffentlicher IPv4-Adresspool**: Eigenschaften der öffentlichen
    NAT-Schnittstelle, erste Adresse und optional letzte Adresse. Ohne Pool
    bleibt das bisherige Masquerading; sonst statisches SNAT auf diese
    Adresse bzw. den aufsteigenden Bereich. Die Adressen müssen bereits auf
    den Router geroutet bzw. passend auf der WAN-Schnittstelle konfiguriert
    sein; RRAS ändert weder IP-Adressen noch Provider-Routing, ARP oder
    Subnetzmaske. Die Eingabe prüft die Adresssyntax, nicht das Routing oder
    die Adressverfügbarkeit.
  - **Adressgebundene Weiterleitungen**: zusätzlich zum Port die öffentliche
    IPv4-Adresse angeben. Auf unterschiedlichen Adressen darf derselbe Port
    unterschiedlich weitergeleitet werden. Eine leere Adresse behält die
    bisherige schnittstellenweite Zuordnung.
  - **Hairpin-NAT** pro Weiterleitung aktivieren: öffentliche Ziel-IPv4
    angeben, Computer im privaten Netz auswählen und die beteiligten
    LAN-Schnittstellen vorher als privat eintragen. Das gleiche Ziel ist
    über die öffentliche Adresse von innen erreichbar. Nur zu dieser
    DNAT-Verbindung gehörende Pakete von einer privaten zu einer privaten
    Schnittstelle werden zusätzlich auf die Gateway-Adresse umgesetzt
    (Backend sieht den Router als Quelle). Direkte LAN-Verbindungen bleiben
    unverändert. Kein Eingriff in andere nftables-Tabellen; Regeln anderer
    Firewalls können weiter blockieren. Bestehende Conntrack-Sitzungen
    behalten ihre bisherigen Zuordnungen bis zum Ende.
  - Alte Konfigurationsdateien bleiben lesbar und behalten dynamisches NAT
    ohne Hairpin. Der Test test_nat.cpp prüft die Regelgenerierung; das
    Skript ./test_nat_netns.sh (iproute2, nftables, curl, Python3, g++,
    Benutzer-/Netzwerk-Namespaces) testet Pool, DNAT, Hairpin und Negativfälle
    in isolierten Netzen. Der neue Pakettest war in der Build-Umgebung wegen
    gesperrtem Netlink nicht ausführbar; auf einem Testsystem nachholen.
- **Statische Routen** werden sofort gesetzt (`ip route add`) und in
  `/etc/ice2k/rras-routes` gemerkt.
- **Beim Systemstart** setzt die Unit `ice2k-rras.service` die
  IP-Weiterleitung, die gemerkten Routen und die Paketfilter wieder.
  Beides -- Unit und das Skript `/usr/local/sbin/ice2k-rras-apply` --
  legt "Konfigurieren und aktivieren" an und schaltet sie ein;
  "Deaktivieren" schaltet sie wieder aus.

Die gewählte Rolle merkt sich `/etc/ice2k/rras.conf`.

## Was noch fehlt

- Einwählserver (Modem/ISDN), RAS-Richtlinien und Protokollierung.
- Die Paketfilter kennen nur IPv4.
- Der private Schlüssel eines WireGuard-Clients wird bewusst nicht
  gespeichert; nach dem Anlegen lässt sich die fertige Konfiguration nur
  in diesem Moment abholen.
- Bei OpenVPN gibt es keine Sperrliste (CRL): ein gelöschter Client
  verliert seine Dateien, ein bereits ausgeliefertes Zertifikat bleibt
  aber gültig.
- Routingprotokolle (RIP, OSPF) -- unter Linux wäre FRR der
  naheliegende Unterbau.
- "LAN- und Einwählrouting" unterscheidet sich derzeit nur im
  gespeicherten Zustand, solange es keine Einwahl gibt.

## Abgleich mit dem Original

Texte und Symbole stammen aus der deutschen `mprsnap.dll` (Windows 2000
SP4, 5.00.2195.6609; die DLL selbst liegt nicht im Repository):

- Startbildschirme "Willkommen" (291) und "Den Routing- und RAS-Server
  konfigurieren" (300-302)
- Zustandstexte "Gestartet" (105), "Beendet" (102) und
  "%s (nicht konfiguriert)" (97), Spalten der Serverstatusliste (45-49,
  91), Menüeintrag "Routing und RAS deaktivieren" (59)
- Setup-Assistent mit den fünf Serverrollen und ihren Beschreibungen
  (Dialog 12611)
- Eigenschaften, Reiter "Allgemein" (Dialog 12517): "Diesen Computer
  aktivieren als:", "Router", "Nur LAN-Routing", "LAN und bei Bedarf
  wählendes Routing", "RAS-Server"
- Symbole unter `res/rras`: Wurzel, Serverstatus sowie der Server in den
  Zuständen gestartet/beendet -- der Knoten wechselt sein Symbol wie im
  Original

Die Dialoge des IP-Routers stecken in `ipsnap.dll`: Der Dialog
"Statische Route" (13012) mit Schnittstelle, Ziel, Netzwerkmaske,
Gateway und Metrik, die Spalten unter "IP-Routing → Allgemein"
(1000-1004) und "Statische Routen" (1019-1023), der Menüeintrag "Neue
Statische Route..." (135) sowie die Werte für Typ ("Dediziert",
"Loopback") und Verbindungsstatus ("Verbindung hergestellt",
"Verbindung getrennt") stammen von dort. "Ansicht" und "Bei Bedarf
herzustellende Wählverbindungen über diese Route initiieren" entfallen,
weil es hier keine Wählverbindungen gibt.

`iprtrmgr.dll` (IP-Routerverwaltung) enthält nur wenige Texte und keine
Dialoge, `mprapi.dll`, `iprtprio.dll` und `ospf.dll` gar keine
Ressourcen, `rasmontr.dll`, `ipmontr.dll`, `ippromon.dll` und
`ifmon.dll` nur netsh-Hilfetexte; daraus war nichts zu übernehmen.
`RASDLG.DLL` enthält die Dialoge des Einwahl-Clients, nicht die der
Konsole. `rtrfiltr.dll` liefert die Paketfilter-Dialoge.

## Bauen

```sh
cd rras && make && ./rras
```
