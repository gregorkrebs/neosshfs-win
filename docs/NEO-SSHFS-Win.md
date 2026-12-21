# NEO SSHFS-Win

NEO SSHFS-Win is a drop-in replacement for [SSHFS-Win](https://github.com/winfsp/sshfs-win). It installs into the same folder (`C:\Program Files\SSHFS-Win`), ships the same programs (`bin\sshfs.exe`, `bin\sshfs-win.exe`) with the same options, and serves the same network paths (`\\sshfs\`, `\\sshfs.r\`, `\\sshfs.k\`, `\\sshfs.kr\`). Programs and drive mappings that work with SSHFS-Win keep working. One difference is intended: a `\\sshfs…` drive is not connected while the server shows a host key that differs from the known one (see [Host keys](#host-keys)). It still needs [WinFsp](https://winfsp.dev).

## What is different

| | SSHFS-Win | NEO SSHFS-Win |
|---|---|---|
| File IDs | `0` for every file and folder | unique and not zero while the drive is connected |
| Creating a folder or file that already exists | "access denied" | "already exists" |
| Host keys (`\\sshfs…` paths) | not checked: any server is accepted | remembered on the first connection; a changed key stops the mount until you accept it |
| Local user in the path (`LOCUSER=`) | may name any local user, whose SSH key is then used | must be the user who connects |
| Connections that drop | the drive hangs | keepalive every 15 seconds, automatic reconnect |
| Server that stops answering | the drive and every program using it hang until sshfs is killed | after 60 seconds the waiting operations fail and the drive reconnects |
| Handles in `sshfs.exe` | about 15 more for every file written and read | constant |
| sshfs | 3.5.2 (stable) / 3.7.1 (beta) | 3.7.1 with the changes below |
| Cygwin, OpenSSH | 2020 | current |

**File IDs.** SFTP does not transfer inode numbers, so SSHFS-Win reports file ID 0 for everything (`fsutil file queryfileid` shows `0x0000000000000000`). Programs that use file IDs to recognise a file, such as Claude Code, refuse to work on such drives. NEO SSHFS-Win numbers files the way libfuse does on Linux:

- Every file and folder gets an ID that is unique and not zero for as long as the drive is connected. After reconnecting, files are numbered again.
- A renamed or moved file keeps its ID; a renamed folder keeps the IDs of everything in it.
- A deleted and re-created file gets a new ID.
- Directory listings and file queries report the same ID.
- Hard links get separate IDs.
- Changes made directly on the server are noticed when sshfs next sees the file (at the latest after its directory cache expires, 20 seconds by default). Until then, a file replaced on the server keeps its old ID.

**Already exists.** SFTP has no "already exists" error. When a program creates a folder or exclusively creates a file that already exists, SSHFS-Win reports "access denied". Tools that create folders before writing, including everything built on Node.js, then fail with `EPERM`. NEO SSHFS-Win reports "already exists" when the path exists. A real permission error is still reported as "access denied".

Both changes are patches to sshfs: [`patches/40-fileid.patch`](../patches/40-fileid.patch) and [`patches/41-exists-errno.patch`](../patches/41-exists-errno.patch).

**No console windows.** When sshfs logs in with a password (`-o password_stdin`), it gives ssh a pseudo terminal, and Cygwin then needs a console for ssh that has no window. Current Cygwin creates it with `bin\cygwin-console-helper.exe`, which NEO SSHFS-Win ships. Without that program, every connection and every reconnect would open a console window (in Windows Terminal, if that is the default terminal), and closing the window would drop the connection.

**No endless waiting.** Three changes keep a drive from hanging ([`patches/42`](../patches/42-conn-cleanup-deadlock.patch), [`43`](../patches/43-destroy-condvars.patch), [`44`](../patches/44-request-timeout.patch)):

- When the connection breaks in the middle of a read or write, sshfs 3.7.1 blocked itself for good. This is fixed with the correction from sshfs 3.7.2.
- The keepalive only notices when the SSH connection is dead. If the server still answers it but no longer handles file requests, sshfs waited forever. Now it ends the connection when requests are waiting and nothing has been received for 60 seconds; the waiting operations report an error and the next one reconnects. A slow connection is not affected. `-o request_timeout=N` sets another time in seconds, `0` turns this off. Without `-o reconnect`, the drive is disconnected instead.
- While the server cannot be reached, waiting operations no longer try to connect one after the other. They fail for five seconds before the next attempt.

An operation that was running when the connection broke can fail and has to be repeated, as with any network drive.

## Host keys

Drives on `\\sshfs\`, `\\sshfs.r\`, `\\sshfs.k\` and `\\sshfs.kr\` paths are connected by the WinFsp launcher, which runs as SYSTEM. SSHFS-Win does not check the server's host key there, so anyone who can redirect the connection can pose as the server and read the password or the files. NEO SSHFS-Win checks it:

- On the first connection to a server, its key is remembered. Later connections work only with the same key.
- If the key has changed, the drive is not connected: `net use` reports system error 67 ("The network name cannot be found"), and the Windows event log (Windows Logs > Application, source "SSHFS-Win", event 11) names the server, the known and the new key, and the command to accept the new one.
- The user who connects the drive decides, in a normal command prompt (no administrator rights needed):

  ```
  "C:\Program Files\SSHFS-Win\bin\sshfs-win.exe" hostkey list
  "C:\Program Files\SSHFS-Win\bin\sshfs-win.exe" hostkey accept HOST[:PORT]
  "C:\Program Files\SSHFS-Win\bin\sshfs-win.exe" hostkey reject HOST[:PORT]
  ```

  `list` shows the changed keys that wait for a decision. `accept` shows the known and the new fingerprint, asks once more and then trusts the new key; connect the drive again. `reject` drops the request; the drive stays unavailable while the server shows that key. Accept a new key only if you know why it changed, for example because the server was reinstalled.
- Programs can ask the user themselves. `hostkey list --json` prints the requests as `{"version":1,"requests":[{"name", "mount", "drive", "since", "known": [...], "fingerprint", "type"}]}`. After the user has checked the fingerprint, `hostkey accept HOST[:PORT] --fingerprint SHA256:…` accepts without a question; if the fingerprint does not match the new key, nothing changes. Without a terminal, `accept` needs `--fingerprint`. NEO SSH-Win Manager asks this way from its next version on.
- Keys in your own `%USERPROFILE%\.ssh\known_hosts` count as well, and `accept` writes the new key there. Keys remembered on the first connection are kept in `C:\ProgramData\SSHFS-Win\hostkeys\<your SID>\`, which only SYSTEM and administrators can change, so the launcher never writes to a file that a user controls.
- To connect without any check, as SSHFS-Win did, pass `-o StrictHostKeyChecking=no` to `sshfs-win svc` (for example in your own launcher entry).

Return codes of `sshfs-win svc` that are new in NEO SSHFS-Win; each is also logged as an event with the same number:

| Code | Meaning |
|---|---|
| 11 | The host key has changed, or could not be checked. |
| 12 | `LOCUSER=` in the path is not the user who connects. |
| 13 | The folder `C:\ProgramData\SSHFS-Win\hostkeys` is missing or not safe to use (it must be a real folder that belongs to SYSTEM or Administrators). Repair or reinstall NEO SSHFS-Win. |

## Other changes to sshfs-win

- **Local user in the path.** With SSHFS-Win, `\\sshfs.k\otheruser=user@host` logs in with the SSH key of `otheruser`, whoever connects. NEO SSHFS-Win connects only if `LOCUSER=` is the user who connects, or if it is left out. User, host and port from the path are checked so that they can never be read as options.
- **Connections that drop.** sshfs sends a keepalive every 15 seconds, gives up after three missed answers, reconnects automatically and stops a connection attempt after 10 seconds. After a reconnect with a password login (`\\sshfs\`, `\\sshfs.r\`), Explorer no longer hangs: SSHFS-Win lost the server's first answer after such a reconnect and waited for it forever ([`patches/00-passwd.patch`](../patches/00-passwd.patch)).
- **Options without a local user.** `sshfs-win svc PREFIX X: -o …` passes the options to sshfs; SSHFS-Win took the first option for the name of the local user.

These changes come from pull requests to SSHFS-Win by phymach ([#482](https://github.com/winfsp/sshfs-win/pull/482)) and 1208nn ([#487](https://github.com/winfsp/sshfs-win/pull/487)). NEO SSHFS-Win adds the protected key folder and the decision on changed keys.

## Installing

There are two packages with the same content: `neosshfs-win-<version>-x64-en.msi` (English) and `neosshfs-win-<version>-x64-de.msi` (German).

**With the setup wizard**, double-click the MSI. If SSHFS-Win is installed, the page "Replace SSHFS-Win" shows:

- what is kept: drive mappings, SSH keys and known hosts in your user folder, and WinFsp;
- which connected SSHFS drives are disconnected.

Choose **Replace** to continue or **Cancel** to change nothing.

**Silently** (for example from a script, or later with winget), SSHFS-Win is replaced without asking:

```
msiexec /i neosshfs-win-<version>-x64-en.msi /qn
```

To install only on computers without SSHFS-Win, add `KEEP_SSHFSWIN=1`. If SSHFS-Win is installed, setup then changes nothing and ends with exit code **1602**:

```
msiexec /i neosshfs-win-<version>-x64-en.msi /qn KEEP_SSHFSWIN=1
```

### What happens when SSHFS-Win is replaced

1. Setup stops all running SSHFS processes from the SSHFS-Win folder, including drives connected with `net use \\sshfs...` (those are stopped through the WinFsp launcher). **Connected SSHFS drives are disconnected**; connect them again afterwards.
2. SSHFS-Win is uninstalled and NEO SSHFS-Win is installed in the same step. If anything fails, Windows Installer restores SSHFS-Win exactly as it was.
3. Afterwards "NEO SSHFS-Win" appears in the list of installed apps instead of "SSHFS-Win". Folder, programs, registry entries and WinFsp launcher entries keep their names and places. Setup also creates `C:\ProgramData\SSHFS-Win\hostkeys` for the remembered host keys.

A newer NEO SSHFS-Win replaces an older one the same way.

## Going back to SSHFS-Win

1. Disconnect all SSHFS drives (in NEO SSH-Win Manager, with `net use X: /delete`, or in Explorer).
2. Uninstall NEO SSHFS-Win: in **Settings > Apps > Installed apps**, choose "NEO SSHFS-Win" and **Uninstall**. Or in an administrator PowerShell:

   ```powershell
   $neo = Get-ItemProperty 'HKLM:\Software\Microsoft\Windows\CurrentVersion\Uninstall\*' |
       Where-Object DisplayName -like 'NEO SSHFS-Win*'
   Start-Process msiexec.exe -ArgumentList '/x', $neo.PSChildName, '/qn' -Wait
   ```

3. Install SSHFS-Win again:

   ```
   winget install SSHFS-Win.SSHFS-Win
   ```

   or download the MSI from <https://github.com/winfsp/sshfs-win/releases>.

Uninstall NEO SSHFS-Win **before** installing SSHFS-Win. The SSHFS-Win installer does not know NEO SSHFS-Win, and both would use the same folder and launcher entries. Drive mappings, SSH keys and WinFsp are not touched by either step. If host keys were remembered, `C:\ProgramData\SSHFS-Win` stays after uninstalling; SSHFS-Win does not use it, so delete it if you no longer need it.

## Building

Requirements:

- [Cygwin](https://cygwin.com) (64 bit) with `gcc-core`, `make`, `meson`, `ninja`, `patch`, `pkg-config`, `libglib2.0-devel`, `git` and `openssh`;
- WinFsp with the features "Developer" and "FUSE for Cygwin", then run `opt/cygfuse/install.sh` from the WinFsp folder in Cygwin;
- [WiX Toolset 3.14](https://github.com/wixtoolset/wix3/releases) (the installer or the binaries ZIP), with the environment variable `WIX` set to its folder;
- the .NET Framework 4 compiler (`csc.exe`), which comes with Windows.

Build from a Cygwin shell, not from Git Bash (its `MSYSTEM` setting breaks meson):

```
make
```

The packages are written to `.build/x64/dist/`. `make rollbacktest` also builds `.build/x64/wix/neosshfs-win-<version>-x64-rollbacktest.msi`, which fails on purpose after copying its files; use it to check that an installed SSHFS-Win is restored.

Do not use `make clean`: it runs `git clean -dffx` and deletes every file that is not committed. Delete `.build` instead.

`tests/fileid-test.ps1` checks the file IDs. It starts a temporary SFTP server from Cygwin on 127.0.0.1, connects a drive with the built `sshfs.exe` (or the one given with `-Sshfs`), runs 17 checks and cleans up. It installs nothing.

## License and credits

NEO SSHFS-Win is a modified version of SSHFS-Win by Bill Zissimopoulos and uses SSHFS by Miklos Szeredi, Nikolaus Rath and others, and WinFsp by Bill Zissimopoulos. Like them, it is licensed under the GNU General Public License, version 2 or later; see [License.txt](../License.txt). [NEO-SSHFS-Win.txt](../NEO-SSHFS-Win.txt), which is installed with the program, lists the changes.
