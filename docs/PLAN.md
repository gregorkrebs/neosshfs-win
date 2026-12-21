# NEO SSHFS-Win – Projektplan

Technischer Name: `neosshfs-win` · Stand: 2026-12-21

## Ziel

NEO SSHFS-Win ist ein Fork von [SSHFS-Win](https://github.com/winfsp/sshfs-win) einschließlich des enthaltenen sshfs-Teils ([libfuse/sshfs](https://github.com/libfuse/sshfs)). Ziel ist ein direkter Ersatz für SSHFS-Win, so wie MariaDB für MySQL: Wer NEO SSHFS-Win installiert, behält alles, was bisher mit SSHFS-Win funktioniert hat.

## Erstes Problem: Datei-ID 0

SSHFS-Win meldet für jede Datei die Datei-ID 0 (`fsutil file queryfileid` → `0x0000000000000000`). Claude Code verweigert deshalb jeden Zugriff auf solche Laufwerke.

Ursache: SFTP überträgt keine Inode-Nummern. sshfs lässt `st_ino` deshalb auf 0, und WinFsp gibt diesen Wert als `IndexNumber` an Windows weiter. Unter Linux vergibt libfuse in diesem Fall eigene Nummern.

## Festlegungen

### Kompatibilität

- Gleiche Adressen: `\\sshfs\`, `\\sshfs.r\`, `\\sshfs.k\`, `\\sshfs.kr\`.
- Gleiche Programme `sshfs.exe` und `sshfs-win.exe` mit denselben Optionen.
- WinFsp bleibt Voraussetzung und wird nicht geforkt.
- Programme, die `C:\Program Files\SSHFS-Win\bin\sshfs.exe` fest eingetragen haben, müssen weiter funktionieren. Installationsordner, Programmnamen und die Registry-Einträge für den WinFsp-Launcher bleiben deshalb gleich.
- Der neue Name „NEO SSHFS-Win“ erscheint nur im Installer, in der Programmliste und in der Doku.

#### So ruft der NEO SSH-Win Manager SSHFS-Win auf

Quelle: `C:\repos\neosshwinmanager\src\sshfs_controller.py` (Stand 2026-12-21). Diese Punkte müssen gleich bleiben:

- Er sucht `sshfs.exe` fest unter `C:\Program Files\SSHFS-Win\bin\` und `C:\Program Files (x86)\SSHFS-Win\bin\`, sonst im `PATH`.
- Er startet `sshfs.exe` direkt mit
  `user@host:pfad X: -pPORT -ovolname=… -odebug -ologlevel=debug1 -oStrictHostKeyChecking=yes -oUserKnownHostsFile=… -oreconnect -oServerAliveInterval=15 -oServerAliveCountMax=3 -oidmap=user -ouid=-1 -ogid=-1 -oumask=000 -ocreate_umask=000 -odefault_permissions`,
  dazu entweder `-oIdentityFile=… -oBatchMode=yes -oPreferredAuthentications=publickey` oder `-oPreferredAuthentications=password,keyboard-interactive -opassword_stdin` (Passwort über stdin).
- Er liest stderr mit und erkennt daran Erfolg („service sshfs has been started“) und Fehler (Anmeldung, Verbindung abgelehnt oder zurückgesetzt). Diese Meldungen dürfen sich nicht ändern.
- Er findet und beendet Prozesse über ihre Namen `sshfs.exe`, `sshfs-win.exe` und `sshfs-win-broker.exe` und nutzt WinFsp-`launchctl` mit den Klassen `sshfs` und `sshfs-win`.
- Er trennt auch Laufwerke, die über `net use` mit `\\sshfs…`-Adressen verbunden sind.

### Datei-IDs

- Jede Datei bekommt für die Dauer der Einbindung eine eindeutige Nummer ungleich 0, wie bei libfuse unter Linux.
- Beim Umbenennen bleibt die Nummer gleich. Wird eine Datei gelöscht und neu angelegt, bekommt sie eine neue.
- `getattr` und `readdir` liefern dieselbe ID.
- Später optional: echte Inode-Nummern vom Server per SSH (verwandt: Upstream-Issue [#469](https://github.com/winfsp/sshfs-win/issues/469)).

### Installer (MSI, WiX)

- Der Installer ersetzt SSHFS-Win.
- Bei normaler Installation zeigt er eine eigene Seite „Ersetzen oder Abbrechen“. Sie zeigt, was erhalten bleibt (Laufwerkszuordnungen, SSH-Schlüssel, WinFsp) und welche verbundenen Laufwerke getrennt werden.
- Bei stiller Installation (`msiexec /qn`, winget) ersetzt er automatisch. Mit `KEEP_SSHFSWIN=1` bricht er stattdessen mit Fehlercode ab.
- SSHFS-Win wird im selben Installer-Vorgang entfernt (`RemoveExistingProducts` nach `InstallInitialize`), damit bei einem Fehler alles zurückgerollt wird.
- Der Rückweg zu SSHFS-Win wird dokumentiert.

Anhaltspunkte aus `sshfs-win.wxs` (Upstream):

- UpgradeCode von SSHFS-Win: x64 `3576E993-BFE0-4707-B6F6-7F26BF88300B`, x86 `DC1B144B-4B64-4245-BC57-959267714315`. Darüber erkennt der neue Installer SSHFS-Win.
- Die Launcher-Einträge unter `HKLM\Software\WOW6432Node\WinFsp\Services\…` zeigen auf `[INSTALLDIR]bin\sshfs-win.exe`. Den Installationsordner merkt sich SSHFS-Win unter `HKLM\Software\SSHFS-Win\InstallDir`.
- Auf diesem Rechner installiert: SSHFS-Win 2021 (x64) 3.5.20357, ProductCode `{746A1587-C9D1-4026-97DB-058CF3952711}`.

### Lizenz

- Bleibt GPL.
- Die Originalprojekte (SSHFS-Win, sshfs) werden genannt, Änderungen gekennzeichnet.

## Arbeitsregeln

- Nichts veröffentlichen oder pushen ohne ausdrückliche Zustimmung.
- Vor jeder Installation von Software erst nachsehen, was schon da ist, und dann fragen.
- Ort des Forks und Sichtbarkeit (privat oder öffentlich) vor dem Anlegen klären.

## Ablauf

1. [x] Prüfen, ob der Name auf GitHub, bei winget und bei Chocolatey frei ist und wie aktiv SSHFS-Win noch gepflegt wird. Ergebnisse unten.
2. [x] Fork mit vollständiger Versionsgeschichte lokal anlegen, unverändert bauen und prüfen, dass er sich wie das Original verhält (Vergleichsbasis). Der Build braucht Cygwin, WinFsp mit Entwicklerteilen und WiX. Ergebnisse unten; Umbenennen und Push auf GitHub stehen noch aus.
3. [x] Datei-IDs umsetzen. Ergebnisse unten.
4. [x] Installer bauen. Ergebnisse unten.
5. [x] Testen (Ergebnisse unten):
   - `fsutil file queryfileid` zeigt unterschiedliche IDs ungleich 0,
   - Einbinden über den Explorer bzw. den WinFsp-Launcher (`net use \\sshfs.kr\…`),
   - Einbinden über den NEO SSH-Win Manager,
   - eine Claude-Code-Sitzung direkt auf dem Laufwerk. Dabei fiel ein zweiter Fehler auf („existiert bereits“ kam als „Zugriff verweigert“ an), behoben mit `patches/41-exists-errno.patch`.
6. [x] Den Build mit Patch 41 auf diesem Rechner installieren und dort erneut prüfen. Ergebnisse unten (Schritt 5).
7. [x] Konsolenfenster bei Passwort-Anmeldung beheben (beim Arbeiten mit dem Manager aufgefallen). Ergebnisse unten (Schritt 5).
8. [x] GitHub: Fork umbenannt in gregorkrebs/neosshfs-win, `main` und `installer` gepusht (2026-12-21, mit Zustimmung). Danach `installer` per Fast-Forward in `main` übernommen; `main` ist jetzt der Standard-Branch auf GitHub, und die Beschreibung des Repos nennt NEO SSHFS-Win statt SSHFS-Win.
9. [x] Aufräumen: Dateien aus früheren Installationen, die nicht zum Paket gehören, aus dem Programmordner entfernt; Konsolenfenster-Fix an echten Laufwerken nachgeprüft. Ergebnisse unten (Schritt 5).
10. [x] Upstream-Sichtung: alle 479 Issues und PRs von SSHFS-Win gesichtet, die wichtigsten nach gregorkrebs/neosshfs-win übernommen (2026-12-21, auf Wunsch). Ergebnisse unten.
11. [x] Host-Schlüssel prüfen und fremde `LOCUSER` ablehnen: Entwurfs-PRs #39 und #38 übernommen und um eine Rückfrage bei geändertem Schlüssel erweitert (`sshfs-win hostkey`), Branch `hostkeys`. Rückfrage im NEO SSH-Win Manager auf dessen Branch `dev-neo-hostkeys`. Gebaut, auf diesem Rechner installiert (mit Zustimmung) und über `net use` geprüft. Gepusht mit Zustimmung (2026-12-21): PR #41, im Manager gregorkrebs/NeoSSHWinManager#70; beide am 2026-12-21 gemergt. Ergebnisse unten.
13. [ ] Hänger beheben (#9, #26), Branch `haenger`: Selbstblockierer nach einem Abriss, Handle-Leck, Server ohne Antwort. Gebaut und getestet, noch nicht installiert und nicht gepusht. Ergebnisse unten.

## Ergebnisse

### Schritt 1: Name und Pflegezustand (geprüft 2026-12-21)

Der Name ist frei:

- **GitHub:** Kein Repository hat „neosshfs“ oder „neo-sshfs“ im Namen, `gregorkrebs/neosshfs-win` ist frei. Unter `gregorkrebs` gibt es aber schon den öffentlichen Fork `gregorkrebs/sshfs-win` (aus PR #474). GitHub erlaubt pro Konto nur einen Fork desselben Originals, und ein Fork eines öffentlichen Repos kann nicht privat sein.
- **winget:** Kein Paket enthält „neosshfs“. Vorhanden sind unter anderem `SSHFS-Win.SSHFS-Win` 3.5.20357, `WinFsp.WinFsp` 2.2.26323 und `GregorKrebs.NeoSSHWinManager` 1.9.0. Eine ID wie `GregorKrebs.NeoSSHFS-Win` ist frei.
- **Chocolatey:** Kein Paket enthält „neosshfs“. SSHFS-Win gibt es dort als `sshfs` 3.5.20357.

Pflegezustand:

- **SSHFS-Win** ist faktisch im Wartungsmodus. Das letzte Release ist v3.7.21011 „SSHFS-Win 2021.1 Beta2“ vom 2021-02-03. Die letzte stabile Version ist v3.5.20357 „SSHFS-Win 2021“ vom 2020-12-22; diese verteilen winget und Chocolatey, und sie ist auch hier installiert. Seitdem kamen 30 Commits auf `master`, fast nur README und .reg-Dateien. Die letzte Codeänderung ist vom 2024-11-21 (Patch `30-stdiomode` für Windows-OpenSSH), 2026 wurden nur README-Ergänzungen übernommen. Offen sind 309 Issues und PRs, darunter 8 PRs mit Fehlerkorrekturen vom Dezember 2026.
- Zum Datei-ID-Problem gibt es upstream kein Issue. Verwandt ist [#469](https://github.com/winfsp/sshfs-win/issues/469) (offen seit 2026-01-02): Wunsch nach echten Inode-Nummern, damit Werkzeuge rekursive Symlinks erkennen.
- **sshfs (libfuse/sshfs):** Releases erscheinen weiter (3.7.7 am 2026-11-11), laut README aber ohne aktive Entwicklung. SSHFS-Win `master` bindet sshfs 3.7.1 (2020-11) als Git-Submodul ein und passt es mit vier Patch-Dateien in `patches/` an.
- **WinFsp** wird aktiv gepflegt: WinFsp 2026 (v2.2) erschien am 2026-11-19.

### Build-Umgebung (eingerichtet 2026-12-21)

| Teil | Stand |
|---|---|
| Cygwin | 3.6.9 unter `C:\tools\cygwin`, mit gcc-core 13.4, make, meson 1.7.2, ninja, patch, pkg-config, libglib2.0-devel, git, openssh 10.3p1 |
| WinFsp | 2026 (2.2.26323); die Funktionen `F.Developer` und `F.Cygfuse` wurden am 2026-12-21 nachinstalliert (`inc`, `lib`, `opt`) |
| FUSE für Cygwin | aus WinFsp 2026 neu eingespielt (`opt/cygfuse/install.sh`); `cygfuse-3.2.dll` ist byte-gleich mit der im installierten SSHFS-Win |
| WiX | 3.14.1 unter `C:\tools\wix314\bin` (offizielles ZIP `wix314-binaries.zip`, ohne Setup). Die Dateien sind nicht signiert, aber byte-gleich mit dem signierten NuGet-Paket `wix` 3.14.1 |
| GitHub-CLI | angemeldet als `gregorkrebs` |

### Schritt 2: Fork und Vergleichsbasis (2026-12-21)

- **Lokaler Fork:** `C:\repos\neosshfs-win`, Branch `master` = `upstream/master` (`06f4fb3`), alle Upstream-Branches und -Tags, 109 Commits. Das Submodul `sshfs` (libfuse/sshfs, 403 Commits, Stand `sshfs-3.7.1`) hat ebenfalls die volle Historie. Remote `upstream` = `https://github.com/winfsp/sshfs-win.git`; ein Remote `origin` ist noch nicht eingetragen.
- **Ziel auf GitHub (entschieden):** Der bestehende Fork `gregorkrebs/sshfs-win` wird in `gregorkrebs/neosshfs-win` umbenannt und bleibt öffentlich und mit winfsp/sshfs-win verknüpft. Umbenannt und gepusht wird erst nach ausdrücklicher Zustimmung.
- **Build:** `make` läuft unverändert in 22 Sekunden durch und erzeugt `.build/x64/dist/sshfs-win-3.7.26355-x64.msi`. Es ist unsigniert, weil das Navimatics-Zertifikat fehlt. Es gibt nur kosmetische Warnungen (meson, ein `putenv`-const-Hinweis in sshfs.c).
- **Dateien:** gleiche Dateinamen wie im installierten SSHFS-Win, bis auf zwei neuere Bibliotheken aus dem aktuellen Cygwin: `cygcrypto-3.dll` (OpenSSL 3) statt `cygcrypto-1.1.dll` und `cygpcre2-8-0.dll` statt `cygpcre-1.dll`.
- **MSI:** Die Launcher-Einträge für `\\sshfs\`, `\\sshfs.r\`, `\\sshfs.k\` und `\\sshfs.kr\`, UpgradeCode, Installationsordner und Registry-Schlüssel sind identisch mit dem installierten Paket. Es unterscheiden sich nur Produktname und Version („SSHFS-Win 2021.1 Beta2“, 3.7.x) und der ProductCode.
- **Verhalten:** Beide `sshfs.exe` (installiert: sshfs 3.5.2, Fork: sshfs 3.7.1) wurden direkt mit den Optionen des NEO SSH-Win Managers gegen einen vorübergehenden lokalen SFTP-Server eingebunden, ohne etwas zu installieren. Ergebnis: gleiche Verzeichnisliste, Anlegen, Umbenennen, Lesen und Löschen funktionieren, gleiche Startmeldung „The service sshfs has been started.“. Beide melden für **jede** Datei und jeden Ordner die Datei-ID `0x0000000000000000`, sowohl über `fsutil file queryfileid` als auch über `GetFileInformationByHandle`. Das Problem ist damit reproduziert.
- **Noch nicht verglichen:** Einbinden über den Explorer bzw. den WinFsp-Launcher (`\\sshfs\…`). Dafür muss das Paket installiert sein; das passiert in Schritt 5 mit dem neuen Installer.

### Schritt 3: Datei-IDs (2026-12-21)

- **Umsetzung:** neue Patch-Datei `patches/40-fileid.patch` für sshfs, im selben Format wie die vier vorhandenen Patches. Sie fügt die Dateien `fileid.c`/`fileid.h` hinzu (rund 360 Zeilen), trägt `fileid.c` in `meson.build` ein und hängt die neue Schicht in `sshfs.c` mit drei Zeilen ein. Das Submodul bleibt unverändert auf libfuse/sshfs 3.7.1.
- **Funktionsweise:** `fileid.c` liegt als eigene Schicht über allen anderen (auch über dem Verzeichnis-Cache von sshfs), ähnlich wie `cache.c`. Eine Tabelle ordnet jedem Pfad eine Nummer zu: `/` hat 1, alle anderen Pfade bekommen der Reihe nach 2, 3, … in der Reihenfolge, in der sie zum ersten Mal auftauchen; vergebene Nummern werden nie wieder verwendet. `rename` verschiebt die Nummer, bei Ordnern auch die aller Einträge darunter; ein ersetztes Ziel verliert seine Nummer. `unlink`, `rmdir`, ein `getattr` mit „existiert nicht“ und erfolgreiches Neuanlegen auf einem bekannten Pfad verwerfen die Nummer. WinFsps Abfrage `<symlink>/.` bekommt die Nummer des Symlinks. Nur das Umbenennen eines Ordners durchsucht die ganze Tabelle, alles andere ist ein einzelner Zugriff.
- **Geprüft im WinFsp-Quelltext (v2.2):** WinFsp übernimmt `st_ino` unverändert als Datei-ID (`FileInfo->IndexNumber = stbuf.st_ino`), wertet `use_ino` nicht aus und ruft für Verzeichniseinträge `getattr` auf, weil sshfs die WinFsp-Fähigkeit `FSP_FUSE_CAP_READDIR_PLUS` nicht anmeldet.
- **Test:** `tests/fileid-test.ps1`, 17 Prüfungen. Mit dem Fork bestehen alle 17, auch mit `-odir_cache=no`. Mit dem installierten Original schlagen die 8 ID-Prüfungen fehl, weil überall 0 steht; die übrigen 9 bestehen dort nur, weil 0 gleich 0 ist. Dateioperationen und die Startmeldung „The service sshfs has been started.“ sind bei beiden gleich.
- **Bekannte Grenzen:**
  - Die Nummern gelten für die Dauer einer Einbindung; nach erneutem Einbinden wird neu nummeriert. Das entspricht der Festlegung.
  - Änderungen, die andere direkt auf dem Server machen, bemerkt sshfs erst, wenn es sie sieht: bei einem `getattr` mit „existiert nicht“ (nach Ablauf des Verzeichnis-Caches, Standard 20 s) oder beim Neuanlegen über das Laufwerk. Bis dahin behält eine auf dem Server ersetzte Datei ihre alte Nummer. Echte Inode-Nummern vom Server (optional, später) würden das lösen.
  - Harte Links bekommen getrennte Nummern, wie bei libfuse ohne `use_ino`.
  - Die Tabelle wächst mit jedem Pfad, der während der Einbindung auftaucht (Pfadlänge plus rund 50 Byte je Eintrag); über das Laufwerk gelöschte Dateien werden entfernt.
- **Offene Beobachtung:** Im allerersten Testlauf wurde einmal eine Nummer übersprungen (`/a.txt` bekam 3 statt 2). In fünf weiteren Läufen, darunter zwei auf nie benutzten Laufwerksbuchstaben und mit einer Testversion, die jedes Vergeben und Verwerfen ausgibt, trat das nicht wieder auf; verworfen wurden dort nur die erwarteten Nummern. Alle Prüfungen jenes Laufs waren grün. Vermutlich hat Windows das neue Laufwerk einmal abgetastet; beim Test mit Explorer und NEO SSH-Win Manager (Schritt 5) darauf achten.

### Schritt 4: Installer (2026-12-21)

- **Pakete:** `make` baut zwei MSI mit gleichem Inhalt, `.build/x64/dist/neosshfs-win-<Version>-x64-de.msi` und `…-en.msi` (Texte in `installer/neo_de-de.wxl` und `installer/neo_en-us.wxl`). Produktname „NEO SSHFS-Win 2026.1 (x64)“, Hersteller „G. Krebs IT Service“, eigene UpgradeCodes (x64 `BA3F7449-9044-41FA-BA72-B6A38E815EA2`, x86 `E9F8C19A-68F9-4A94-B2A5-0BFBDA8F870D`). Ordner `SSHFS-Win`, Registry-Schlüssel `HKLM\Software\SSHFS-Win` und die Launcher-Einträge bleiben wie bei SSHFS-Win. Zusätzlich wird `NEO-SSHFS-Win.txt` installiert (Herkunft und Änderungen, GPL). Dialogbild `art/wixdialog-NEO.bmp`.
- **Ersetzen:** Die Upgrade-Tabelle erkennt SSHFS-Win (beide Architekturen, jede Version) und ältere oder gleich alte NEO-Builds; eine neuere NEO-Version blockiert. `RemoveExistingProducts` steht direkt nach `InstallInitialize`, damit ein Fehler SSHFS-Win wiederherstellt. Vorher darf keine verzögerte Aktion stehen (sonst Fehler 2613, ICE63).
- **Eigene Aktionen** (`installer/NeoCustomActions.cs`, C# 5 für das .NET-Framework-4-`csc.exe`, mit DTF/`MakeSfxCA` aus dem WiX-SDK verpackt):
  - `NeoCheckKeep`: Mit `KEEP_SSHFSWIN=1` und installiertem SSHFS-Win endet Setup mit 1602, ohne etwas zu ändern.
  - `NeoDetectMounts`: füllt die Seite „SSHFS-Win ersetzen“ mit den verbundenen Laufwerken (sshfs-Prozesse aus dem SSHFS-Win-Ordner, dazu die Instanzen des WinFsp-Launchers aus `launchctl list`).
  - `NeoStopProcesses` (sofort, vor `InstallValidate`): stoppt Launcher-Instanzen der Klassen `sshfs`, `sshfs.r`, `sshfs.k`, `sshfs.kr` über `launchctl stop` (das dürfen laut Launcher-Einstellung `D:P(A;;RPWPLC;;;WD)` alle Benutzer, auch ohne Adminrechte; die Prozesse selbst laufen als SYSTEM) und beendet dann `sshfs.exe`, `sshfs-win.exe` und `ssh.exe` aus den SSHFS-Win-Ordnern.
- **Seite „SSHFS-Win ersetzen“** zwischen Willkommen und Funktionsauswahl, nur wenn SSHFS-Win installiert ist; Knopf „Ersetzen“ bzw. „Replace“.
- **Makefile:** neue Produktvariablen, Ziel `$(Status)/ca` für die eigenen Aktionen, `light` je Sprache, `make rollbacktest` für ein Testpaket, das nach dem Kopieren der Dateien absichtlich scheitert. Die Warnungen ICE40 (REINSTALLMODE) und ICE61 (gleiche Version wird ersetzt) sind gewollt. Signieren schlägt ohne Zertifikat fehl; das Paket wird trotzdem gebaut.

### Schritt 5: Tests (2026-12-21)

- **Seite „SSHFS-Win ersetzen“** (deutsch und englisch, ohne Adminrechte über die Oberfläche geklickt): zeigt „SSHFS-Win 2021 (x64) 3.5.20357“ und die vier damals verbundenen Laufwerke J:, L:, R:, S:; Zurück, Ersetzen und Abbrechen funktionieren; Abbrechen endet mit 1602.
- **`KEEP_SSHFSWIN=1`:** mit Oberfläche und still (`/qn`, mit Adminrechten) Ende mit 1602 vor jeder Änderung; SSHFS-Win und laufende Laufwerke unverändert. Still ohne Adminrechte verweigert Windows die Installation schon vorher (1625).
- **Rollback-Test** (`make rollbacktest`, still mit Adminrechten): Setup stoppt die Laufwerke, entfernt SSHFS-Win, kopiert die neuen Dateien und scheitert dann absichtlich (1603). Danach ist SSHFS-Win wieder installiert, mit byte-gleichen Dateien und denselben Launcher-Einträgen.
- **Installation** (still, mit Adminrechten): Exit 0. In der Programmliste steht nur noch „NEO SSHFS-Win 2026.1 (x64)“ von „G. Krebs IT Service“. Alle 19 Programmdateien sind byte-gleich mit dem Build, die Launcher-Einträge unverändert. Eine Altlast von früher blieb zunächst im Ordner liegen, weil sie nicht zum Paket gehört: `sshfs.exe.stackdump` (Absturz des alten sshfs vom 2026-04-07); später entfernt, siehe „Aufräumen“.
- **Datei-ID-Test** mit der installierten `sshfs.exe`: 17 von 17.
- **WinFsp-Launcher:** `net use X: \\sshfs.kr\Administrator@127.0.0.1!2222\cygdrive\c\…\remote` gegen den Test-Server verbindet; Datei-IDs ungleich 0. `launchctl list` liefert `OK` und je Zeile „Klasse Instanz“; `launchctl stop` ohne Adminrechte beendet die Instanz, das Laufwerk verschwindet.
- **NEO SSH-Win Manager:** `SSHFSController().mount()` aus `C:\repos\neosshwinmanager_full` (Schlüssel-Anmeldung, Test-Benutzerprofil) bindet über die installierte `sshfs.exe` ein; Datei-IDs eindeutig und ungleich 0; das echte `~/.ssh/known_hosts` blieb unverändert.
- **Claude-Code-Sitzung** (Claude Code 2.1.353, `claude -p` mit Read/Write/Edit):
  - Im Wurzelordner eines Laufwerks arbeitet Claude Code grundsätzlich nicht („root of a drive or network share“), unabhängig von sshfs. Tests deshalb in einem Unterordner.
  - Mit der zuerst installierten Version (nur Patch 40) scheiterte das Write-Werkzeug mit `EPERM: operation not permitted, mkdir 'X:\claude-ordner'`, weil der Ordner schon existierte (siehe Patch 41).
  - Mit Patch 41: Datei in neuem Unterordner anlegen, lesen, zweimal bearbeiten, lesen – „OK eins/ZWEI/DREI“; danach neue Datei in vorhandenem Ordner anlegen und vorhandene Datei überschreiben – ebenfalls OK.
- **Update auf den Build mit Patch 41** (NEO über NEO, still, mit Adminrechten, während ein Manager-Laufwerk und ein Launcher-Laufwerk verbunden waren): Exit 0, neuer ProductCode `{D69993E0-0CB1-4A9D-A3E5-D205281CE387}`. Das Log zeigt `NEO: launchctl stop sshfs.kr …: OK` und `NEO: stopped sshfs.exe` für das Manager-Laufwerk; danach läuft kein sshfs mehr, beide Laufwerke sind getrennt. Alle 17 Dateien in `bin` sind byte-gleich mit dem Build. Die Zeile `could not stop ssh.exe … Zugriff verweigert` ist harmlos: Der ssh.exe gehörte zur gerade gestoppten Launcher-Instanz (läuft als SYSTEM) und beendete sich selbst; die Datei wurde ohne Neustart ersetzt.
- **Nach dem Update** mit der installierten `sshfs.exe`: Test „existiert bereits“ 6 von 6 (183, 183, 80, echter Rechtefehler weiterhin 5, neuer Ordner, `mkdir -p` über vorhandenen Ordner). Claude-Code-Sitzung auf einem über den Manager eingebundenen Laufwerk: Datei in neuem Unterordner anlegen, lesen, bearbeiten, zweite Datei im vorhandenen Ordner anlegen, erste Datei überschreiben – „OK“; Datei-IDs ungleich 0 und verschieden.
- **Konsolenfenster bei Passwort-Anmeldung** (nach dem Update aufgefallen): Beim Einbinden mit Passwort über den Manager ging ein Windows-Terminal-Fenster mit dem Titel `…\bin\sshfs.exe` auf. Es schloss sich nicht, und nach dem Schließen kam es wieder, weil ssh damit endete und sshfs mit `-oreconnect` neu verband. Beim Trennen blieb es mit dem Exit-Code von ssh stehen.
  - Ursache: Mit `-opassword_stdin` gibt sshfs ssh ein Pseudo-Terminal (`sshfs.c`, Funktion `start_ssh`: `setsid()`, dann `open(ptyname)`). `setsid()` gibt die unsichtbare Konsole frei, die der Manager mit `CREATE_NO_WINDOW` angelegt hat. Beim Öffnen des Pseudo-Terminals legt Cygwin 3.6 eine neue, versteckte Konsole an und startet dafür `/bin/cygwin-console-helper.exe` mit `SW_HIDE`. Das Programm fehlte im Paket, also fiel Cygwin auf `AllocConsole()` zurück. Diese Konsole ist sichtbar, und weil Windows Terminal das Standard-Terminal ist, landet sie dort. `CYGWIN=disable_pcon` ändert nichts. Mit Schlüssel-Anmeldung tritt der Fehler nicht auf. Das alte SSHFS-Win brachte eine ältere Cygwin-Version mit, die das Hilfsprogramm nicht brauchte.
  - Behebung: `cygwin-console-helper` in `BinExtra` im Makefile, damit liegt es in `bin` und im MSI.
  - Test, nachgestellt wie der Manager (`CREATE_NO_WINDOW`, Passwort über stdin), gegen den Test-Server: ohne das Hilfsprogramm je Verbindung ein neues Windows-Terminal-Fenster; mit dem installierten Update 0 Fenster nach dem Einbinden, nach Verbindungsabbruch und Neuverbindung (Laufwerk sofort wieder lesbar) und nach dem Trennen mit `taskkill /F`; es bleiben keine Prozesse übrig. Das Update (ProductCode `{B48BC865-FFDB-4D73-BD60-9F2848EA82A7}`) lief mit Exit 0, alle 18 Dateien in `bin` sind byte-gleich mit dem Build.
  - Die Log-Zeile `could not stop ssh.exe … Zugriff verweigert` beim Update ist ein Rennen: `TerminateProcess` meldet „Zugriff verweigert“, wenn der Prozess sich schon beendet, und ssh endet, sobald sein sshfs gestoppt ist.
  - Praxistest: zwei echte Laufwerke (L:, S:), über den NEO SSH-Win Manager 1.9.0 mit `-opassword_stdin` eingebunden: 0 sichtbare Fenster. Die Konsolen von ssh laufen versteckt.
- **Aufräumen:** Im Programmordner lagen noch zwei Dateien aus früheren Installationen, die nicht zum Paket gehören, darunter `sshfs.exe.stackdump`. Beide sind entfernt; in `C:\Program Files\SSHFS-Win` liegen jetzt nur noch `bin`, `dev`, `etc`, `License.txt` und `NEO-SSHFS-Win.txt`.
- **Patch 41 („existiert bereits“):** SFTP v3 kennt keinen Fehler „existiert bereits“; `mkdir` auf einen vorhandenen Ordner und exklusives Anlegen einer vorhandenen Datei enden mit `SSH_FX_FAILURE` → EPERM → Windows-Fehler 5. Unter Linux fällt das nicht auf, weil der Kernel vorher selbst nachsieht. Patch 41 meldet EEXIST, wenn der Pfad existiert (bei `open` aus dem ohnehin mitgeschickten `stat`). Test (`CreateDirectoryW`/`CreateFileW CREATE_NEW`): vorhandener Ordner → 183, vorhandene Datei → 80, Ordner in schreibgeschütztem Ordner → weiterhin 5. Upstream-sshfs hat seit 3.7.2 eine ähnliche Korrektur nur für `mkdir` (dfd4cba), die aber jeden EPERM in EEXIST verwandelt, auch echte Rechtefehler.
- **Hinweis für eigene Tests:** Wer `sshfs.exe` direkt startet, muss dessen `bin`-Ordner vorne in den `PATH` setzen (wie der Manager); sonst nimmt sshfs das Windows-eigene OpenSSH.

### Schritt 10: Upstream-Sichtung (2026-12-21)

- **Umfang:** 479 Einträge in winfsp/sshfs-win (445 Issues, davon 301 offen; 34 PRs, davon 8 offen, 18 übernommen, 8 ohne Übernahme geschlossen). Übernommen als 36 Issues (#1–#36, je Thema eins, weitere upstream-Meldungen desselben Themas darin aufgelistet), 3 Entwurfs-PRs (#37–#39) und eine angeheftete Übersicht (#40) mit der Liste, was nicht übernommen wurde und warum. Upstream wurde nicht benachrichtigt: keine @-Erwähnungen, Links über `redirect.github.com`, nachgeprüft (keine Querverweise in den upstream-Issues).
- **Sicherheit, von SSHFS-Win geerbt:** Die `\\sshfs*`-Pfade prüfen den Host-Schlüssel nie (`-oUserKnownHostsFile=/dev/null -oStrictHostKeyChecking=no`, #1). Der Launcher läuft als SYSTEM, und ein `LOCUSER=` im UNC-Pfad hat Vorrang vor dem anfragenden Benutzer `%U`; bei `\\sshfs.k\` wird dann dessen `id_rsa` gelesen (#2, aus dem Code abgeleitet). Beides behebt Entwurfs-PR #39 (aus upstream #482), der dafür das Verhalten gegenüber SSHFS-Win ändert.
- **Nachgewiesen** gegen den Test-Server: Ohne Patch 41 scheitern `git init` und `git clone` mit `…/.git/: Permission denied` (upstream #53, #436), mit Patch 41 klappen sie. Python `os.stat` liefert verschiedene `st_ino` ungleich 0, `os.path.samefile` und `shutil.copy` stimmen (upstream #162, #349). Deshalb #4 und #5 als behoben geschlossen. Nicht nachvollziehbar in NEO: Löschen eines Symlinks löscht das Ziel (upstream #278, #6 geschlossen) und `echo > Datei` mit VolumePrefix (upstream #286).
- **PRs:** #37 (upstream #486) und #39 beheben denselben Fehler mit fd 1 unterschiedlich, nur einer von beiden soll übernommen werden. #38 (upstream #487) lässt `sshfs-win svc` Optionen ohne LOCUSER annehmen. Alle drei sind sauber auf `main` übertragen, kompilieren, und alle Patches passen auf sshfs 3.7.1. Ins MSI gebaut und im Betrieb getestet sind sie noch nicht.
- **Werkzeuge** (nicht im Repository): Daten und Skripte in `C:\tmp\neosshfs-upstream` (`all.jsonl`, `issue_spec.py`, `create_issues.py`, `create_prs.py`, `create_overview.py`, `created.json` mit der Zuordnung upstream → neu).

### Schritt 11: Host-Schlüssel (2026-12-21)

- **Entscheidung:** NEO prüft auf den `\\sshfs*`-Pfaden den Host-Schlüssel. Ein geänderter Schlüssel verhindert das Einbinden, bis der Benutzer entscheidet: `sshfs-win hostkey list`, `accept HOST[:PORT] [--fingerprint SHA256:…]`, `reject HOST[:PORT]`. Ein Programm wie der Manager liest die Rückfragen mit `hostkey list --json` (Format `{"version":1,"requests":[…]}`), stellt die Frage selbst und ruft dann `accept … --fingerprint` auf. Vorhandene Befehle und Optionen bleiben gleich; `hostkey` ist ein dritter Modus neben `cmd` und `svc`. `-o StrictHostKeyChecking=no` (oder `=off`) unter den Zusatzoptionen von `svc` schaltet die Prüfung ab wie bei SSHFS-Win.
- **Übernommen** (Branch `hostkeys` von `main`, `cherry-pick -x`): upstream #482 von phymach (Keepalive und Reconnect, Härtung, Explorer-Hänger; Entwurfs-PR #39) und #487 von 1208nn (Optionen ohne LOCUSER; Entwurfs-PR #38). Den Konflikt in `do_svc` von Hand gelöst. Der README-Abschnitt aus #482 ist nicht übernommen, die README von SSHFS-Win bleibt unverändert. In der Nachricht von #487 führt der Link auf upstream #461 über `redirect.github.com`, damit beim Push nach `main` kein Verweis upstream entsteht (Commits aus Forks erzeugen dort sonst „referenced“-Einträge, siehe upstream #484). #486 (Entwurfs-PR #37) ist nicht übernommen, weil #482 denselben Fehler mit fd 1 behebt.
- **Ablage:** Der Launcher läuft als SYSTEM und soll nie in eine Datei schreiben, die ein Benutzer kontrolliert. Deshalb zwei Dateien, beide als `UserKnownHostsFile`:
  - `C:\ProgramData\SSHFS-Win\hostkeys\<SID>\known_hosts`: beim ersten Kontakt gemerkte Schlüssel (`accept-new`), nur SYSTEM schreibt.
  - `%USERPROFILE%\.ssh\known_hosts` des Benutzers: SYSTEM liest nur; `hostkey accept` schreibt dort als Benutzer.
  - OpenSSH nimmt den Schlüssel an, wenn er in irgendeiner der Dateien passt. Ein angenommener Schlüssel in der Benutzerdatei hat also Vorrang vor dem alten in der Ablage.
- **Rechte:** Das MSI legt `SSHFS-Win` und `hostkeys` an mit `D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;;0x1200a9;;;BU)` (Benutzer lesen nur, legen nichts an; `InstallerVersion` 500 für `PermissionEx`). sshfs-win legt den Benutzerordner an mit SYSTEM und Administratoren Vollzugriff, der Benutzer liest und löscht. Vor jeder Nutzung prüft sshfs-win jede Ebene: echter Ordner (keine Junction), Besitzer SYSTEM oder Administratoren, sonst Rückgabecode 13. Neue Dateien bekommen von Cygwin ein ACL aus dem POSIX-Modus (ohne `noacl` in `fstab`), bei der `known_hosts` von ssh mit `Jeder:(R)`. sshfs-win setzt das ACL deshalb zurück, sodass die Datei die Rechte des Ordners erbt.
- **Ablauf beim Einbinden** (`do_svc`): Erst prüft `ssh -G` Host, Port und `HostKeyAlias`. Dann verbindet `ssh` einmal mit denselben Dateien, `BatchMode` und allen Anmeldearten aus. Die Schlüsselprüfung kommt vor der Anmeldung, es wird kein Passwort und kein Schlüssel versucht. Bei „REMOTE HOST IDENTIFICATION HAS CHANGED“ holt `ssh-keyscan` den neuen Schlüssel noch einmal. Er wird nur behalten, wenn sein Fingerabdruck zu dem passt, den ssh gesehen hat. Ergebnis ist eine Rückfrage-Datei `pending-<name>` im Benutzerordner, ein Ereignis 11 (Anwendung, Quelle „SSHFS-Win“, über `eventcreate`) und Rückgabecode 11. Sonst startet sshfs mit `StrictHostKeyChecking=accept-new,CheckHostIP=no,UpdateHostKeys=no` und beiden Dateien. Diese Optionen stehen vor den Zusatzoptionen, und ssh nimmt jeweils den ersten Wert. Dazu kommen `ssh-keygen.exe` und `ssh-keyscan.exe` in `bin` (`BinExtra`).
- **LOCUSER:** Ein `LOCUSER=`, das nicht der anfragende Benutzer ist, oder ein `LOCUSER=` ohne anfragenden Benutzer, während sshfs-win als SYSTEM läuft: Ereignis 12 und Rückgabecode 12.
- **Tests** (Build, nicht installiert). SYSTEM über eine vorübergehende geplante Aufgabe, die nur feste Schritte kannte und sich selbst austrug. Test-Server auf 127.0.0.1:2222 mit drei Host-Schlüsseln A, B, C:
  - Erstkontakt (A) bindet ein, der Schlüssel liegt danach in der Ablage. Zweites Einbinden ebenfalls.
  - Wechsel auf B: abgelehnt, Rückgabecode 11, Ereignis 11 mit beiden Fingerabdrücken und dem genauen `accept`-Befehl, Rückfrage-Datei mit geerbten Rechten.
  - Als Benutzer ohne Adminrechte: `list` zeigt die Rückfrage. `accept` ohne Terminal → 2, mit falschem Fingerabdruck → 1 und `known_hosts` unverändert, mit richtigem (auch ohne `SHA256:`) → 0. Die Rechte der eigenen `known_hosts` und `known_hosts.old` bleiben unverändert.
  - Danach bindet B ein. Wechsel auf C: abgelehnt, „known“ nennt A und B. `reject` → 0, ein zweites `reject` → 1.
  - Rückfrage im Pseudo-Terminal (Cygwin `script`): „n“ ändert nichts, „j“ nimmt an.
  - `StrictHostKeyChecking=no` bindet trotz geändertem Schlüssel ein. Fremdes `LOCUSER` und `LOCUSER` ohne anfragenden Benutzer → 12.
  - Ablage als Ordner eines Benutzers oder als Junction → 13. Fehlende Ablage: `list` meldet „keine“.
  - `-osshfs_debug` zeigt, dass ssh die geplanten Optionen bekommt. Ein Benutzer ohne Adminrechte kann keine Rückfrage in die Ablage schreiben.
  - Danach Ablage entfernt, `known_hosts` byte-genau zurückgesetzt, Test-sshd gestoppt.
- **Installiert** (2026-12-21, mit Zustimmung, still über NEO 2026.1 mit gleicher Versionsnummer): Exit 0, neuer ProductCode `{7F800DF6-F0CA-4D90-BC4E-6536645923A9}`. Die 20 Dateien in `bin` sind byte-gleich mit dem Build. `C:\ProgramData\SSHFS-Win` und `hostkeys` gehören SYSTEM und haben die geplanten Rechte. Die Manager-Laufwerke L: und S: wurden dabei wie angekündigt getrennt.
- **Ende-zu-Ende über den WinFsp-Launcher** (`net use X: \\sshfs.kr\…` gegen den Test-Server):
  - Erstkontakt verbindet.
  - Nach dem Schlüsselwechsel meldet `net use` „Systemfehler 67 – Der Netzwerkname wurde nicht gefunden“; mehr gibt der Launcher nicht weiter. Ereignis 11 nennt den Benutzer als `RECHNER\Name` und den Pfad der installierten `sshfs-win.exe`.
  - `hostkey list --json` liefert die Rückfrage. Die Manager-Logik (`src/neo_hostkeys.py` aus `dev-neo-hostkeys`) liest sie, der Dialog ist auf Deutsch und Englisch geprüft. `accept` mit dem gezeigten Fingerabdruck schreibt den Schlüssel in `%USERPROFILE%\.ssh\known_hosts`, danach verbindet `net use` wieder.
  - Danach `known_hosts` byte-genau zurückgesetzt und die Test-Datei aus der Ablage gelöscht. Als Benutzer klappt das mit normalem Löschen, `Remove-Item -Force` scheitert, weil es zuerst die Attribute ändern will.
- **Manager** (NEO SSH-Win Manager, Branch `dev-neo-hostkeys` von `origin/main`, PR gregorkrebs/NeoSSHWinManager#70):
  - Beim Start und bei jedem Abgleich der Laufwerke liest er nur die Änderungszeit des Ablageordners. Nur wenn sie sich ändert, ruft er `sshfs-win hostkey list --json` im Hintergrund auf.
  - Er fragt mit „Später entscheiden“ (Standard), „Ablehnen“ und „Neuen Schlüssel annehmen“ (rot) und ruft dann `accept … --fingerprint` oder `reject` auf.
  - Texte in allen 12 Sprachen. Die ganze Testsuite ist grün (1169 bestanden, 2 übersprungen).
- **Bekannte Grenzen:**
  - Wechselt der Schlüssel während einer bestehenden Verbindung, scheitert das Wiederverbinden, aber die Rückfrage entsteht erst beim nächsten Einbinden.
  - Wie bei OpenSSH `accept-new` wird ein Schlüssel eines Typs, der für den Server noch nicht bekannt ist, ohne Rückfrage gemerkt.
  - Legt ein Benutzer `C:\ProgramData\SSHFS-Win` vor der Installation an, bleibt er Besitzer. sshfs-win lehnt die Ablage dann mit 13 ab. Abhilfe: Ordner löschen, NEO reparieren.
  - Nicht getestet: die Rückfrage in einem echten Windows-Konsolenfenster und die Ablage `default` (wenn sich der Benutzer nicht auflösen lässt).
- **Nebenbefund upstream (sshfs 3.7.1):** In `ssh_opts[]` fehlt das Komma zwischen `"PubkeyAcceptedKeyTypes"` und `"PubkeyAuthentication"`, deshalb kann sshfs keine der beiden Optionen an ssh durchreichen.

### Schritt 13: Hänger (2026-12-21)

- **Nachgestellt** mit `tests/hang-test.py` (eigener SFTP-Server auf 127.0.0.1, davor ein Vermittler, der die Leitung kappt, stumm schaltet oder drosselt; eingebunden in einen Ordner, damit ein Hänger weder Explorer noch PowerShell blockiert):

  | Fall | SSHFS-Win 3.5.20357 | NEO bis Schritt 11 | mit 42–44 |
  |---|---|---|---|
  | Abriss beim Schreiben oder Lesen | erholt sich | hängt für immer, gleich beim ersten Abriss | nach 0,4 s wieder nutzbar |
  | SFTP-Server antwortet nicht, sshd lebt | hängt für immer | hängt für immer | Fehler nach 60 s, danach wieder nutzbar |
  | Server nicht erreichbar, 12 Zugriffe zugleich | 68 s | 68 s | 5 s |
  | 1000 kleine Dateien | +15.000 Handles | +15.000 Handles | +6 Handles |

- **Patch 42** (sshfs 3.7.2, 6c1b92d): `clean_req` rief `request_free` auf, das dieselbe Sperre noch einmal anfordert. Der Fehler kam mit sshfs 3.7.0. Entfällt mit sshfs 3.7.7.
- **Patch 43:** `pthread_cond_destroy` für offene Dateien, Lese-Blöcke und synchrones Schreiben. Unter Linux ohne Wirkung, unter Cygwin hängen daran Windows-Handles.
- **Patch 44:** Wächter `request_timeout` (Standard 60 s, 0 = aus) und 5 s Pause nach einem gescheiterten Verbindungsversuch. Gezählt wird nur, wenn Anfragen offen sind und gar nichts empfangen wird. Beendet wird die ssh-Verbindung, nicht das Laufwerk. Der Wächter braucht `sshfs.lock` nicht, weil es beim Verbinden gehalten wird.
- **Aus upstream 478 (#26) nicht übernommen:**
  - Wächter in der dortigen Form: misst ab dem Absenden, trifft also auch langsame Leitungen, und beendet das ganze Laufwerk.
  - Windows-Events statt Semaphore: nach Patch 43 bleibt kein Leck, das sie beheben würden.
  - Notbremse nach 32 Fehlern in 10 s: `SSH_FX_FAILURE` kommt auch bei harmlosen Fehlern, das Laufwerk würde grundlos verschwinden.
  - Lese-Handles nur je Lesevorgang: zwei Anfragen mehr je Lesen; auf dem Server bleiben auch ohne das keine Handles offen (12.000 Dateien, 3 offene).
  - Entfernen von `30-stdiomode.patch`: wird für das OpenSSH von Windows gebraucht.
- **Tests:** `hang-test.py` 12 von 12, `fileid-test.ps1` 17 von 17, beide mit dem fertig gebauten Paket. Die Gegenprobe mit 100 kB/s läuft auch mit `request_timeout=10` durch.
- **sshfs 3.7.7** (Branch `sshfs-3.7.7`): 43 und 44 passen dort unverändert, 42 muss entfallen.
- **Grenzen:** Welcher Fall den Robocopy-Hänger vom 2026-12-18 ausgelöst hat, ist nicht belegt; mit SSHFS-Win 3.5.20357 blieb im Test nur der nicht antwortende Server für immer hängen. Nicht getestet: Anmeldung mit Passwort beim Wiederverbinden, echter Standby, Einbinden über den Launcher mit den neuen Patches.

### Build-Hinweise

- **Branches:** `master` ist ein unveränderter Spiegel von `upstream/master`. `main` ist die Entwicklungslinie von NEO SSHFS-Win, Arbeitszweige gehen von `main` ab (Schritt 3: `fileid`, Schritte 4 und 5: `installer`; beide sind in `main` übernommen).
- **Anleitung für Benutzer** (Installation, still, `KEEP_SSHFSWIN`, Rückweg zu SSHFS-Win, Bauen): [`docs/NEO-SSHFS-Win.md`](NEO-SSHFS-Win.md).
- **Datei-ID-Test:** nach dem Build in PowerShell `.\tests\fileid-test.ps1` aufrufen (optional `-Sshfs <Pfad>`, `-ExtraOptions '-odir_cache=no'`). Der Test startet einen vorübergehenden SFTP-Server aus Cygwin nur auf 127.0.0.1:2222, bindet ein, prüft und räumt wieder auf; er installiert nichts. Der Rückgabewert ist die Zahl der fehlgeschlagenen Prüfungen.
- **Änderungen an sshfs:** In einem Clone des Submoduls (mit `core.autocrlf=false` **vor** dem Auschecken) die Patches `00`–`30` mit `patch --binary -p1` anwenden und als Basis-Commit festhalten, die NEO-Patches ab `40` mit `git am` darauf, dann ändern und mit `git format-patch -1 --stdout --no-signature > patches/4x-name.patch` exportieren. Das Makefile wendet alle Patches beim Build in Namensreihenfolge mit `patch --binary -p1` an.
- Den Build in einer Cygwin-Shell starten (z. B. aus PowerShell: `C:\tools\cygwin\bin\bash.exe -lc "cd /cygdrive/c/repos/neosshfs-win && WIX=C:/tools/wix314 make"`), nicht aus Git Bash: Dessen `MSYSTEM=MINGW64` lässt meson abbrechen.
- `make clean` führt `git clean -dffx` aus und löscht alle nicht eingecheckten Dateien, auch eine nicht eingecheckte `docs/PLAN.md`. Zum Aufräumen nur `.build` löschen.
- Im Repository gilt `core.autocrlf=false` (systemweit ist bei Git für Windows `true` eingestellt). Sonst bekämen Patches und Skripte Windows-Zeilenenden.

## Vorschläge und offene Fragen

- **Ort und Sichtbarkeit des Forks:** entschieden, siehe Schritt 2.
- **Basis:** `master` von SSHFS-Win (2021.1 Beta2 plus 30 Commits, sshfs 3.7.1). Verglichen wird mit dem unverändert gebauten `master` und mit dem hier installierten SSHFS-Win 3.5.20357.
- **Wohin die sshfs-Änderungen kommen:** entschieden – als Patch-Dateien in `patches/`, wie upstream (siehe Schritt 3).
- **Später:** Mit der WinFsp-Fähigkeit `FSP_FUSE_CAP_READDIR_PLUS` könnte WinFsp die Attribute direkt aus `readdir` übernehmen statt für jeden Eintrag `getattr` aufzurufen. Das wäre schneller beim Auflisten großer Ordner; die Datei-IDs aus `readdir` sind dafür schon vorbereitet.
- **Später:** sshfs auf 3.7.7 aktualisieren (neuere Korrekturen). Nicht Teil der ersten Schritte. Jetzt Issue #22.
- **Host-Schlüssel und fremde `LOCUSER`:** entschieden – NEO prüft und lehnt ab, mit Rückfrage bei geändertem Schlüssel (siehe Schritt 11).
- **Entwurfs-PRs und Issues zu Schritt 11:** entschieden – #37–#39 sind als ersetzt durch #41 geschlossen. #1, #2, #7, #8 und #10 schließen sich beim Merge von #41 (Schlüsselwörter im PR-Text).
