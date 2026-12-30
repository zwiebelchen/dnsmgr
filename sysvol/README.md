# SYSVOL synchronization / SYSVOL-Replikation

`sysvolmgr` (German/English desktop console) is available from **AD Sites and
Services → Replication → Manage SYSVOL** and the `dcpromo` status page.
`sysvolctl` is the equivalent root-only CLI. Package: `ice2k-sysvol`.

## Design and boundaries / Prinzip und Grenzen

Samba AD replicates the AD database through DRS, but this component supplies
separate, **one-way file synchronization from the current PDC emulator**
to other Samba DCs in the same domain. It is not FRS, DFS-R, a Microsoft DC
replication protocol, or a bidirectional GPO editor. Edit GPOs and logon
scripts on the PDC only, including when using the local ice2k tools. The
receiver exposes read-only SYSVOL/NETLOGON. Existing sessions may need to
reconnect after the atomic directory exchange. This tool neither changes
AD objects nor copies `sam.ldb`, `idmap.ldb`, passwords or Kerberos keys.

An SSH connection using a dedicated Ed25519 key and a separately verified
Ed25519 host key transfers an uncompressed ZIP with a strict manifest and
SHA-256 file hashes. The source authorizes that key with OpenSSH `restrict`
and a fixed export command only. No shell, writer or port-forwarder is
needed. No sshd configuration is changed. A regular directory on a local
Linux filesystem supporting ACLs, xattrs and `renameat2(RENAME_EXCHANGE)`
is required at `/var/lib/samba/sysvol`. Symlinks, hardlinks, mounted paths,
external xattr databases, special files, file capabilities, case collisions,
more than 20,000 entries or more than 512 MiB of file contents are refused.
Samba allocates numeric IDs per DC, so they normally differ. The receiver
resolves the source SIDs to its own IDs, lets Samba store the NT ACL and
verifies that the security descriptor is unchanged. `idmap.ldb` is never
copied or modified; a SID without an unambiguous local ID stops the sync. Native SELinux/xattr errors also block.

Before importing, the realm, domain SID, PDC owner, GPO IDs and LDAP versions
must agree. `GPT.INI` versions must match AD; source and resulting target
must pass `samba-tool ntacl sysvolcheck`. The source is re-read to detect
concurrent changes. The receiving staging tree must reproduce file hashes,
mode, owner, mtime and native xattrs exactly, including `security.NTACL`
(or `user.NTACL`) and POSIX ACL xattrs. There is no automatic `sysvolreset`.
See Samba's [samba-tool reference](https://www.samba.org/samba/docs/current/man-html/samba-tool.8.html).

Before the first import and before any source deletion, an operator reviews
a preview and confirms its exact source/destination hashes. Subsequent
five-minute polls only apply non-deleting updates. Each poll transfers a complete
verified snapshot (not rsync/delta transfer); suitable for modest SYSVOL trees. A local change relative
to the last successful import blocks even an explicitly approved import.
The old tree is retained outside the exported shares and the last unchanged
managed backup is pruned only after a new successful exchange. Failure of
post-swap checks restores the original and keeps the rejected tree. A journal
blocks further updates after interruption. All CLI operations are serialized.

## Einrichtung (DE)

1. Auf beiden frischen Test-DCs `ice2k-sysvol` installieren, `samba-tool drs
   showrepl` und Domänen-Sicherung prüfen. PDC-Emulator in `domadmin` ablesen.
   Samba und OpenSSH mit Sicherheitsupdates einsetzen. Auf dem PDC muss
   `sshd` den konfigurierten Ed25519-Hostschlüssel auf Port 22 anbieten und
   Root-Anmeldung **nur per Schlüssel mit erzwungenem Befehl** erlauben
   (`PermitRootLogin forced-commands-only`, sofern mit den übrigen
   Administrationsanforderungen vereinbar). Bestehende SSH-Konfiguration
   kontrollieren, keine Passwortanmeldung oder frei nutzbaren Schlüssel für
   diesen Dienst aktivieren. Der Administrator richtet SSH selbst ein.
2. Auf dem Empfänger in den vorhandenen `[sysvol]` und `[netlogon]`-Abschnitten
   von `smb.conf` jeweils `read only = yes` setzen, mit `testparm` prüfen und
   im Wartungsfenster die Samba-Konfiguration tatsächlich neu laden. Keine
   anderen Share-Einstellungen oder Pfade ändern. Keine GPO-Änderungen auf
   diesem DC durchführen.
3. Auf dem PDC in `sysvolmgr` → **Quelle / PDC** Quelle freigeben, den
   SSH-Hostschlüssel kopieren und über einen vertrauenswürdigen Kanal auf den
   Empfänger bringen. Auf dem Empfänger **Empfänger** wählen, PDC-FQDN und
   geprüften Hostschlüssel speichern, den öffentlichen Empfänger-Schlüssel
   kopieren. Der private Schlüssel bleibt root-lesbar auf dem Empfänger.
4. Auf dem PDC unter **Hinzufügen** eine eindeutige Empfängerkennung und dessen
   überprüften öffentlichen Schlüssel eintragen. Das Werkzeug verwaltet nur
   seine mit `ice2k-sysvol:<Kennung>` markierten Zeilen in
   `/root/.ssh/authorized_keys`, andere bleiben erhalten. Gegebenenfalls
   vorhandene sshd-Regeln bzw. `AuthorizedKeysFile` prüfen. Widerrufen entfernt
   nur die gewählte gekennzeichnete Zeile; Quelle sperren deaktiviert alle
   Exporte, behält die Schlüssel aber bei.
5. Empfänger: **Vorschau abrufen**, neue, geänderte und entfernte Pfade prüfen,
   **Vorschau anwenden** bestätigen. Ein veralteter Plan wird verworfen.
   `samba-tool ntacl sysvolcheck`, `samba-tool drs showrepl` und GPO-Anwendung
   von einem Test-Client auf beiden DCs kontrollieren, bevor dieser DC
   produktiv verwendet wird. Bestehende SMB-Verbindungen neu verbinden.
6. **Automatik starten** aktiviert `ice2k-sysvol.timer` (alle fünf Minuten
   nach Abschluss eines Laufs). Status aktualisieren, `journalctl -u
   ice2k-sysvol.service` und letzte Ausführung ansehen. Änderungen auf dem
   PDC sollten übernommen werden, Löschungen erst nach neuer Bestätigung.
   Bei PDC-Wechsel alten Export sperren, neuen PDC mit beschreibbaren SYSVOL/NETLOGON-Freigaben freigeben, dort den
   Empfänger autorisieren, neuen geprüften Hostschlüssel speichern und eine
   neue Vorschau anwenden. Vorherigen Baum behalten.

## Setup (EN)

1. Install `ice2k-sysvol` on both test DCs and verify DRS and a tested AD
   backup. Find the PDC emulator in `domadmin`. Use security-updated Samba
   and OpenSSH. On the PDC, sshd must offer the configured Ed25519 host key on
   port 22 and permit root **forced-command key authentication only**
   (`PermitRootLogin forced-commands-only` if appropriate for the rest of
   the administration setup). Do not permit root password login or grant an
   unrestricted key to this service. The administrator configures sshd.
2. On the receiver set `read only = yes` in both existing `[sysvol]` and
   `[netlogon]` sections of `smb.conf`, validate using `testparm`, and actually
   reload Samba during a maintenance window. Keep other share settings.
   Do not edit GPO files on the receiver, even from its local admin tools.
3. On the PDC open **Source / PDC**, enable the source and securely copy its
   SSH host key to the receiver. On the receiver open **Receiver**, save the
   PDC FQDN and independently verified host key; copy the receiver public
   key. Its private key remains root-only on the receiver.
4. Back on the PDC, **Add** a unique receiver label and the verified public
   key. The tool manages only its marked `ice2k-sysvol:<label>` entries in
   `/root/.ssh/authorized_keys`, preserving unrelated keys. Check sshd rules,
   including `AuthorizedKeysFile`, if needed. Revoke removes that marked
   key only; Disable source blocks all exports but retains the keys.
5. On the receiver fetch a preview, review all additions, changes and
   removals, then apply the preview. A stale plan is rejected. Test
   `samba-tool ntacl sysvolcheck`, `samba-tool drs showrepl` and GPO application
   against both DCs before using the replica in production. Reconnect any
   existing SMB sessions.
6. Start automatic sync to enable `ice2k-sysvol.timer` (five minutes after
   each run completes). Refresh the status, inspect `journalctl -u
   ice2k-sysvol.service` and the last result. Non-deleting changes propagate;
   deletions require a new approved preview. When transferring the PDC role,
   disable the old export, enable the new one with writable SYSVOL/NETLOGON shares, authorize the receiver, save
   the independently verified new host key and apply a fresh preview.

## CLI / Recovery (DE/EN)

Run `sysvolctl` as root. `status` prints the local identity, public keys,
source configuration, authorized labels, timer, baseline and last result.

```
sysvolctl source-enable                  # PDC only
sysvolctl authorize dc2 'ssh-ed25519 AAAA...'  # PDC: verified receiver key
sysvolctl configure dc1.example.test 'ssh-ed25519 AAAA...' # receiver: PDC host key
sysvolctl preview                        # receiver: returns approval token
sysvolctl apply <approval-from-preview>  # receiver: explicit approval
sysvolctl enable                         # after successful first import
sysvolctl disable                        # stop timer
sysvolctl revoke dc2                     # PDC
sysvolctl source-disable                 # PDC
sysvolctl recover                        # receiver: undo interrupted swap after verification
```

**DE:** Bei Konflikt Automatik stoppen, GPO-Änderungen und Replikation auf
beiden DCs untersuchen und nicht blind `baseline.json` löschen. Lokale
Änderungen fachlich auf dem PDC zusammenführen und den letzten bekannten
Empfängerstand anhand der Sicherung bzw. zuverlässiger externer Sicherung
wiederherstellen; dann erneut prüfen. Wenn eine Transaktion unterbrochen
wurde, `pending.json` unter `/var/lib/ice2k/sysvol` und die dort genannte
private Sicherung unter `/var/lib/samba/.ice2k-sysvol-*` erhalten.
**Abbruch wiederherstellen** / `sysvolctl recover` stoppt die Automatik und
stellt nur dann den alten Baum wieder her, wenn beide Bäume exakt zu den
Journal-Hashes passen. Andernfalls bleiben beide erhalten: manuelle Recovery
im Wartungsfenster, mit unabhängiger Sicherung, ist erforderlich. Auch bei
ACL- oder SID-Abweichungen niemals automatisch ACLs zurücksetzen oder
`idmap.ldb` kopieren. Unbenutzte abgelehnte Bäume nach Prüfung und externer
Sicherung manuell aufräumen. Bei Deinstallation bleiben Daten, Schlüssel und
markierte SSH-Einträge erhalten (vorher widerrufen/Quelle sperren).

**EN:** On conflict stop the timer, investigate policy edits and AD replication
on both DCs; do not blindly delete `baseline.json`. Reconcile legitimate
changes on the PDC and restore the known previous receiver tree from a
verified backup, then recheck. For an interrupted transaction preserve
`pending.json` under `/var/lib/ice2k/sysvol` and the referenced private backup
under `/var/lib/samba/.ice2k-sysvol-*`. **Recover interrupted sync** / `sysvolctl
recover` stops the timer and restores the original tree only if both trees
exactly match journal hashes; otherwise both are retained and require manual
recovery in a maintenance window with an independent backup. Never reset
ACLs or copy `idmap.ldb` automatically to deal with mapping/ACL failures.
Remove rejected trees manually only after validation and external backup.
Package removal retains state, keys and marked SSH entries; revoke/disable
source first.

## Tests

`make -C sysvol test`: isolated temporary filesystem trees, actual directory
exchange, binary user xattrs, ID translation and mocked AD/SSH.

Tested on 30 December 2026 between two Samba 4.19 DCs whose ID maps differed:
SSH export, preview, first import, identical NT ACLs on both sides,
`sysvolcheck`, SMB reads and refused writes on the receiver, automatic update,
approved deletion and refusal after a local edit. Not tested: client GPO
application, the Tk console, and the timer under a real systemd.
