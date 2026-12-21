# NEO SSHFS-Win

NEO SSHFS-Win is a drop-in replacement for [SSHFS-Win](https://github.com/winfsp/sshfs-win). It installs into the same folder (`C:\Program Files\SSHFS-Win`), ships the same programs (`bin\sshfs.exe`, `bin\sshfs-win.exe`) with the same options, and serves the same network paths (`\\sshfs\`, `\\sshfs.r\`, `\\sshfs.k\`, `\\sshfs.kr\`). Programs and drive mappings that work with SSHFS-Win keep working. It still needs [WinFsp](https://winfsp.dev).

## What is different

| | SSHFS-Win | NEO SSHFS-Win |
|---|---|---|
| File IDs | `0` for every file and folder | unique and not zero while the drive is connected |
| Creating a folder or file that already exists | "access denied" | "already exists" |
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
3. Afterwards "NEO SSHFS-Win" appears in the list of installed apps instead of "SSHFS-Win". Folder, programs, registry entries and WinFsp launcher entries keep their names and places.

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

Uninstall NEO SSHFS-Win **before** installing SSHFS-Win. The SSHFS-Win installer does not know NEO SSHFS-Win, and both would use the same folder and launcher entries. Drive mappings, SSH keys and WinFsp are not touched by either step.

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
