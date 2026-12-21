<#
.SYNOPSIS
    Prüft die Datei-IDs, die ein sshfs.exe von NEO SSHFS-Win (oder SSHFS-Win) meldet.

.DESCRIPTION
    Startet einen vorübergehenden SFTP-Server (sshd aus Cygwin) nur auf 127.0.0.1,
    bindet ihn mit dem angegebenen sshfs.exe als Laufwerk ein – mit denselben Optionen
    wie der NEO SSH-Win Manager – und prüft die Anforderungen aus docs/PLAN.md:

      - jede Datei hat eine ID ungleich 0, und die IDs sind eindeutig,
      - getattr (Datei öffnen) und readdir (Verzeichnis auflisten) liefern dieselbe ID,
      - Umbenennen und Verschieben behalten die ID, auch für alles unter einem Ordner,
      - Löschen und neu Anlegen ergibt eine neue ID,
      - ersetzt ein Umbenennen eine Datei, hat das Ziel danach die ID der Quelle.

    Danach werden Laufwerk und Server wieder beendet. Es wird nichts installiert.
    Der Rückgabewert ist die Zahl der fehlgeschlagenen Prüfungen.

.EXAMPLE
    .\tests\fileid-test.ps1
    Prüft das zuletzt gebaute sshfs.exe aus .build\x64\root\bin.

.EXAMPLE
    .\tests\fileid-test.ps1 -ExtraOptions '-odir_cache=no'
    Prüft zusätzlich ohne den Verzeichnis-Cache von sshfs.

.EXAMPLE
    .\tests\fileid-test.ps1 -Sshfs 'C:\Program Files\SSHFS-Win\bin\sshfs.exe'
    Prüft das installierte SSHFS-Win (das Original meldet überall die ID 0).
#>
param(
    [string]$Sshfs = (Join-Path $PSScriptRoot '..\.build\x64\root\bin\sshfs.exe'),
    [string]$Letter,
    [string]$CygwinRoot = 'C:\tools\cygwin',
    [int]$Port = 2222,
    [string]$WorkDir = (Join-Path $env:TEMP 'neosshfs-test'),
    [string[]]$ExtraOptions = @()
)

$ErrorActionPreference = 'Stop'
$Sshfs = (Resolve-Path $Sshfs).Path
$bash = Join-Path $CygwinRoot 'bin\bash.exe'
if (-not (Test-Path $bash)) { throw "Cygwin nicht gefunden: $bash" }
if ($WorkDir -match '\s') { throw "WorkDir darf keine Leerzeichen enthalten: $WorkDir" }

# --- Hilfsfunktionen für Datei-IDs (Windows-API) --------------------------------------

if (-not ('NeoFileId' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

public static class NeoFileId {
    // Pack = 4: die FILETIME-Felder sind in Windows nur auf 4 Byte ausgerichtet
    [StructLayout(LayoutKind.Sequential, Pack = 4)]
    struct BHFI {
        public uint Attr; public long Created, Accessed, Written;
        public uint VolumeSerial, SizeHigh, SizeLow, Links, IndexHigh, IndexLow;
    }
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern SafeFileHandle CreateFileW(string name, uint access, uint share, IntPtr sa,
        uint disposition, uint flags, IntPtr template);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool GetFileInformationByHandle(SafeFileHandle h, out BHFI info);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool GetFileInformationByHandleEx(SafeFileHandle h, int infoClass, IntPtr buf, uint size);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern bool MoveFileExW(string from, string to, uint flags);

    static SafeFileHandle Open(string path, uint access) {
        // 7 = alle Freigaben, 3 = OPEN_EXISTING, 0x02000000 = FILE_FLAG_BACKUP_SEMANTICS (auch Ordner)
        var h = CreateFileW(path, access, 7, IntPtr.Zero, 3, 0x02000000, IntPtr.Zero);
        if (h.IsInvalid) throw new Win32Exception(Marshal.GetLastWin32Error(), path);
        return h;
    }

    // Datei-ID wie bei fsutil file queryfileid (über das Öffnen der Datei, also getattr)
    public static ulong Get(string path) { return GetId(path, 0x02000000); }

    // Datei-ID eines Symlinks selbst, ohne ihm zu folgen (FILE_FLAG_OPEN_REPARSE_POINT)
    public static ulong GetLink(string path) { return GetId(path, 0x02000000 | 0x00200000); }

    static ulong GetId(string path, uint flags) {
        var h0 = CreateFileW(path, 0x80 /* FILE_READ_ATTRIBUTES */, 7, IntPtr.Zero, 3, flags, IntPtr.Zero);
        if (h0.IsInvalid) throw new Win32Exception(Marshal.GetLastWin32Error(), path);
        using (var h = h0) {
            BHFI i;
            if (!GetFileInformationByHandle(h, out i)) throw new Win32Exception(Marshal.GetLastWin32Error(), path);
            return ((ulong)i.IndexHigh << 32) | i.IndexLow;
        }
    }

    // Datei-IDs aus der Verzeichnisliste (FileIdBothDirectoryInfo, also readdir)
    public static Dictionary<string, ulong> List(string dir) {
        var result = new Dictionary<string, ulong>(StringComparer.Ordinal);
        const int size = 64 * 1024;
        IntPtr buf = Marshal.AllocHGlobal(size);
        try {
            using (var h = Open(dir, 0x01 /* FILE_LIST_DIRECTORY */ | 0x80)) {
                int infoClass = 11; // FileIdBothDirectoryRestartInfo, danach FileIdBothDirectoryInfo
                while (GetFileInformationByHandleEx(h, infoClass, buf, size)) {
                    infoClass = 10;
                    int offset = 0;
                    while (true) {
                        IntPtr e = IntPtr.Add(buf, offset);
                        int next = Marshal.ReadInt32(e, 0);
                        int nameLen = Marshal.ReadInt32(e, 60);
                        ulong id = (ulong)Marshal.ReadInt64(e, 96);
                        string name = Marshal.PtrToStringUni(IntPtr.Add(e, 104), nameLen / 2);
                        result[name] = id;
                        if (next == 0) break;
                        offset += next;
                    }
                }
                int err = Marshal.GetLastWin32Error();
                if (err != 18 /* ERROR_NO_MORE_FILES */) throw new Win32Exception(err, dir);
            }
        } finally { Marshal.FreeHGlobal(buf); }
        return result;
    }

    // Umbenennen und dabei ein vorhandenes Ziel ersetzen (MOVEFILE_REPLACE_EXISTING)
    public static void MoveReplace(string from, string to) {
        if (!MoveFileExW(from, to, 1)) throw new Win32Exception(Marshal.GetLastWin32Error(), from + " -> " + to);
    }
}
'@
}

$script:failed = 0
$script:passed = 0
function Test-Check([string]$Name, [bool]$Ok, [string]$Detail = '') {
    if ($Ok) { $script:passed++; Write-Host ("  [OK]     {0}" -f $Name) -ForegroundColor Green }
    else     { $script:failed++; Write-Host ("  [FEHLER] {0}" -f $Name) -ForegroundColor Red }
    if ($Detail) { Write-Host ("           {0}" -f $Detail) }
}
function Format-Id([UInt64]$Id) { '0x{0:x16}' -f $Id }

function Invoke-Native([scriptblock]$Block) {
    # Windows PowerShell 5.1 macht aus stderr-Ausgaben nativer Programme Fehler,
    # die bei ErrorActionPreference=Stop abbrechen würden.
    $ErrorActionPreference = 'Continue'
    & $Block 2>&1 | ForEach-Object { "$_" }
}

function Invoke-Cygwin([string]$Command) {
    # Achtung: Windows PowerShell 5.1 entfernt doppelte Anführungszeichen in Argumenten
    # nativer Programme; die Befehle hier verwenden deshalb nur einfache.
    $out = Invoke-Native { & $bash -lc $Command }
    if ($LASTEXITCODE -ne 0) { throw "Cygwin-Befehl fehlgeschlagen ($LASTEXITCODE): $Command`n$out" }
    $out
}

# --- Testserver vorbereiten -------------------------------------------------------------

if (-not $Letter) {
    $used = @((Get-PSDrive -PSProvider FileSystem).Name)
    $Letter = (90..72 | ForEach-Object { [string][char]$_ } | Where-Object { $used -notcontains $_ } | Select-Object -First 1)
    if (-not $Letter) { throw 'Kein freier Laufwerksbuchstabe gefunden.' }
}
$D = "${Letter}:"
if (Test-Path "$D\") { throw "Laufwerk $D ist schon belegt." }
if (Get-NetTCPConnection -State Listen -LocalPort $Port -ErrorAction SilentlyContinue) { throw "Port $Port ist schon belegt." }

if (Test-Path $WorkDir) { Remove-Item -Recurse -Force $WorkDir }
New-Item -ItemType Directory -Force "$WorkDir\remote\sub\tief" | Out-Null
'Datei A' | Set-Content "$WorkDir\remote\a.txt" -Encoding ascii
'Datei B' | Set-Content "$WorkDir\remote\b.txt" -Encoding ascii
'Datei C' | Set-Content "$WorkDir\remote\sub\c.txt" -Encoding ascii
'Datei D' | Set-Content "$WorkDir\remote\sub\tief\d.txt" -Encoding ascii
New-Item -ItemType Directory -Force "$WorkDir\remote\links\zielordner" | Out-Null
'Ziel' | Set-Content "$WorkDir\remote\links\zieldatei.txt" -Encoding ascii

$cw = (Invoke-Cygwin "cygpath -u '$WorkDir'" | Select-Object -Last 1).Trim()
# Symlinks legt Cygwin an, damit der SFTP-Server sie als Symlinks meldet
Invoke-Cygwin "cd '$cw/remote/links' && ln -s zielordner link-ordner && ln -s zieldatei.txt link-datei && ln -s fehlt.txt link-verwaist" | Out-Null
Invoke-Cygwin "cd '$cw' && ssh-keygen -q -t ed25519 -N '' -C neosshfs-testhost -f hostkey && ssh-keygen -q -t ed25519 -N '' -C neosshfs-testclient -f clientkey && cp clientkey.pub authorized_keys && chmod 600 hostkey clientkey" | Out-Null
@"
Port $Port
ListenAddress 127.0.0.1
HostKey $cw/hostkey
PidFile $cw/sshd.pid
AuthorizedKeysFile $cw/authorized_keys
PubkeyAuthentication yes
PasswordAuthentication no
KbdInteractiveAuthentication no
StrictModes no
Subsystem sftp /usr/sbin/sftp-server
SshdSessionPath /usr/sbin/sshd-session
SshdAuthPath /usr/sbin/sshd-auth
LogLevel VERBOSE
"@ | Set-Content "$WorkDir\sshd_config" -Encoding ascii
Invoke-Cygwin "/usr/sbin/sshd -t -f '$cw/sshd_config'" | Out-Null

$sshfsProc = $null
$sshdStarted = $false
try {
    Start-Process -FilePath $bash -ArgumentList "-lc `"exec /usr/sbin/sshd -D -E $cw/sshd.log -f $cw/sshd_config`"" -WindowStyle Hidden | Out-Null
    $sshdStarted = $true
    for ($i = 0; $i -lt 40 -and -not (Get-NetTCPConnection -State Listen -LocalPort $Port -ErrorAction SilentlyContinue); $i++) { Start-Sleep -Milliseconds 250 }
    if (-not (Get-NetTCPConnection -State Listen -LocalPort $Port -ErrorAction SilentlyContinue)) { throw "sshd lauscht nicht auf Port $Port (siehe $WorkDir\sshd.log)." }

    # --- Einbinden wie der NEO SSH-Win Manager ----------------------------------------
    $key = ($WorkDir -replace '\\', '/') + '/clientkey'
    $sshfsArgs = @(
        "$env:USERNAME@127.0.0.1:$cw/remote", $D, "-p$Port", '-ovolname=neosshfs-test',
        '-odebug', '-ologlevel=debug1',
        '-oStrictHostKeyChecking=no', '-oUserKnownHostsFile=/dev/null',
        '-oreconnect', '-oServerAliveInterval=15', '-oServerAliveCountMax=3',
        '-oidmap=user', '-ouid=-1', '-ogid=-1', '-oumask=000', '-ocreate_umask=000', '-odefault_permissions',
        "-oIdentityFile=$key", '-oBatchMode=yes', '-oPreferredAuthentications=publickey'
    ) + $ExtraOptions
    $oldPath = $env:PATH
    $env:PATH = (Split-Path $Sshfs) + ';' + $oldPath
    $sshfsProc = Start-Process -FilePath $Sshfs -ArgumentList $sshfsArgs -WindowStyle Hidden -PassThru `
        -RedirectStandardError "$WorkDir\sshfs.err" -RedirectStandardOutput "$WorkDir\sshfs.out"
    $env:PATH = $oldPath
    for ($i = 0; $i -lt 60 -and -not (Test-Path "$D\a.txt") -and -not $sshfsProc.HasExited; $i++) { Start-Sleep -Milliseconds 500 }
    if (-not (Test-Path "$D\a.txt")) { throw "Einbinden fehlgeschlagen (siehe $WorkDir\sshfs.err)." }

    Write-Host ''
    Write-Host "Datei-ID-Test: $Sshfs"
    Write-Host ("  " + ((Invoke-Native { & $Sshfs -V }) -join ', ') + " – Laufwerk $D" + $(if ($ExtraOptions) { " – zusätzlich: $($ExtraOptions -join ' ')" }))
    Write-Host ''

    # --- 1. Vorhandene Dateien ---------------------------------------------------------
    $paths = '\', '\a.txt', '\b.txt', '\sub', '\sub\c.txt', '\sub\tief', '\sub\tief\d.txt'
    $ids = [ordered]@{}
    foreach ($p in $paths) { $ids[$p] = [NeoFileId]::Get($D + $p) }
    $zero = @($paths | Where-Object { $ids[$_] -eq 0 })
    Test-Check 'Jede Datei und jeder Ordner hat eine ID ungleich 0' ($zero.Count -eq 0) `
        (($paths | ForEach-Object { "$_ = $(Format-Id $ids[$_])" }) -join ', ')
    $distinct = @($ids.Values | Sort-Object -Unique)
    Test-Check 'Die IDs sind eindeutig' ($distinct.Count -eq $paths.Count) "$($distinct.Count) verschiedene IDs für $($paths.Count) Pfade"

    $fsutil = (Invoke-Native { fsutil file queryfileid "$D\a.txt" } | Out-String)
    $fsutilId = if ($fsutil -match '0x([0-9a-fA-F]+)') { [Convert]::ToUInt64($Matches[1], 16) } else { $null }
    Test-Check 'fsutil file queryfileid zeigt dieselbe ID' ($fsutilId -eq $ids['\a.txt'] -and $fsutilId -ne 0) $fsutil.Trim()

    $again = @($paths | Where-Object { [NeoFileId]::Get($D + $_) -ne $ids[$_] })
    Test-Check 'Die IDs bleiben bei erneuter Abfrage gleich' ($again.Count -eq 0) ($again -join ', ')

    # --- 2. getattr und readdir --------------------------------------------------------
    $mismatch = @()
    foreach ($dir in '\', '\sub', '\sub\tief') {
        $list = [NeoFileId]::List($D + $dir + $(if ($dir -eq '\') { '' } else { '\' }))
        foreach ($name in $list.Keys) {
            $child = switch ($name) {
                '.'     { $dir }
                '..'    { $parent = Split-Path $dir; if (-not $parent) { '\' } else { $parent } }
                default { ($dir.TrimEnd('\') + '\' + $name) }
            }
            $expected = [NeoFileId]::Get($D + $child)
            if ($list[$name] -ne $expected) { $mismatch += "$dir -> $name : Liste $(Format-Id $list[$name]), Datei $(Format-Id $expected)" }
        }
    }
    Test-Check 'Verzeichnisliste (readdir) und Datei (getattr) liefern dieselbe ID' ($mismatch.Count -eq 0) ($mismatch -join '; ')

    # --- 3. Umbenennen und Verschieben -------------------------------------------------
    Rename-Item "$D\a.txt" 'a2.txt'
    $idA2 = [NeoFileId]::Get("$D\a2.txt")
    Test-Check 'Umbenennen behält die ID' ($idA2 -eq $ids['\a.txt']) "a.txt $(Format-Id $ids['\a.txt']) -> a2.txt $(Format-Id $idA2)"

    Move-Item "$D\a2.txt" "$D\sub\a3.txt"
    $idA3 = [NeoFileId]::Get("$D\sub\a3.txt")
    Test-Check 'Verschieben in einen anderen Ordner behält die ID' ($idA3 -eq $ids['\a.txt']) "-> sub\a3.txt $(Format-Id $idA3)"

    Rename-Item "$D\sub" 'sub2'
    $after = @{
        '\sub'            = [NeoFileId]::Get("$D\sub2")
        '\sub\c.txt'      = [NeoFileId]::Get("$D\sub2\c.txt")
        '\sub\tief'       = [NeoFileId]::Get("$D\sub2\tief")
        '\sub\tief\d.txt' = [NeoFileId]::Get("$D\sub2\tief\d.txt")
    }
    $changed = @($after.Keys | Where-Object { $after[$_] -ne $ids[$_] })
    $idA3b = [NeoFileId]::Get("$D\sub2\a3.txt")
    Test-Check 'Ordner umbenennen behält die IDs des Ordners und aller Einträge darunter' ($changed.Count -eq 0 -and $idA3b -eq $ids['\a.txt']) ($changed -join ', ')

    # --- 4. Löschen und neu anlegen ----------------------------------------------------
    Remove-Item "$D\b.txt"
    'Datei B neu' | Set-Content "$D\b.txt" -Encoding ascii
    $idBnew = [NeoFileId]::Get("$D\b.txt")
    $known = @($ids.Values)
    Test-Check 'Löschen und neu anlegen ergibt eine neue ID' ($idBnew -ne 0 -and $known -notcontains $idBnew) "alt $(Format-Id $ids['\b.txt']), neu $(Format-Id $idBnew)"

    Remove-Item "$D\sub2\tief\d.txt"; Remove-Item "$D\sub2\tief"
    New-Item -ItemType Directory "$D\sub2\tief" | Out-Null
    $idTiefNew = [NeoFileId]::Get("$D\sub2\tief")
    Test-Check 'Ordner löschen und neu anlegen ergibt eine neue ID' ($idTiefNew -ne 0 -and $known -notcontains $idTiefNew) "alt $(Format-Id $ids['\sub\tief']), neu $(Format-Id $idTiefNew)"

    # --- 5. Umbenennen mit Ersetzen (z. B. „sicheres Speichern“ von Editoren) ----------
    'x' | Set-Content "$D\x.txt" -Encoding ascii
    'y' | Set-Content "$D\y.txt" -Encoding ascii
    $idX = [NeoFileId]::Get("$D\x.txt"); $idY = [NeoFileId]::Get("$D\y.txt")
    [NeoFileId]::MoveReplace("$D\x.txt", "$D\y.txt")
    $idYafter = [NeoFileId]::Get("$D\y.txt")
    $content = (Get-Content "$D\y.txt")
    Test-Check 'Ersetzt ein Umbenennen eine Datei, hat das Ziel die ID der Quelle' ($idYafter -eq $idX -and $idX -ne $idY -and $content -eq 'x') "x.txt $(Format-Id $idX), y.txt vorher $(Format-Id $idY), nachher $(Format-Id $idYafter)"

    # --- 6. Viele neue Dateien ---------------------------------------------------------
    New-Item -ItemType Directory "$D\viele" | Out-Null
    1..50 | ForEach-Object { "$_" | Set-Content "$D\viele\f$_.txt" -Encoding ascii }
    $newIds = @(1..50 | ForEach-Object { [NeoFileId]::Get("$D\viele\f$_.txt") })
    $all = @($newIds) + @($known) + @($idBnew, $idTiefNew, $idX)
    $uniqueAll = @($all | Where-Object { $_ -ne 0 } | Sort-Object -Unique)
    Test-Check '50 neue Dateien bekommen neue, eindeutige IDs ungleich 0' (($newIds | Where-Object { $_ -eq 0 }).Count -eq 0 -and $uniqueAll.Count -eq $all.Count) "$($uniqueAll.Count) eindeutige IDs von $($all.Count)"
    $listViele = [NeoFileId]::List("$D\viele\")
    $listMismatch = @(1..50 | Where-Object { $listViele["f$_.txt"] -ne $newIds[$_ - 1] })
    Test-Check 'Auch für diese liefert die Verzeichnisliste dieselben IDs' ($listMismatch.Count -eq 0) ("abweichend: " + ($listMismatch -join ', '))

    # --- 7. Symlinks ----------------------------------------------------------------
    $linkNames = 'zielordner', 'zieldatei.txt', 'link-ordner', 'link-datei', 'link-verwaist'
    $linkIds = @{}
    foreach ($n in $linkNames) { $linkIds[$n] = [NeoFileId]::GetLink("$D\links\$n") }
    $linkUnique = @($linkIds.Values | Where-Object { $_ -ne 0 } | Sort-Object -Unique)
    Test-Check 'Symlinks haben eigene, eindeutige IDs ungleich 0 (auch ein verwaister)' ($linkUnique.Count -eq $linkNames.Count) `
        (($linkNames | ForEach-Object { "$_ = $(Format-Id $linkIds[$_])" }) -join ', ')
    $listLinks = [NeoFileId]::List("$D\links\")
    $linkListMismatch = @($linkNames | Where-Object { $listLinks[$_] -ne $linkIds[$_] })
    Test-Check 'Die Verzeichnisliste liefert für Symlinks dieselben IDs' ($linkListMismatch.Count -eq 0) ("abweichend: " + ($linkListMismatch -join ', '))
    $followDir = [NeoFileId]::Get("$D\links\link-ordner")
    $followFile = [NeoFileId]::Get("$D\links\link-datei")
    Test-Check 'Wer einem Symlink folgt, landet bei der ID des Ziels' ($followDir -eq $linkIds['zielordner'] -and $followFile -eq $linkIds['zieldatei.txt']) `
        "link-ordner -> $(Format-Id $followDir), link-datei -> $(Format-Id $followFile)"
    $linkAgain = @($linkNames | Where-Object { [NeoFileId]::GetLink("$D\links\$_") -ne $linkIds[$_] })
    Test-Check 'Die IDs der Symlinks bleiben danach gleich' ($linkAgain.Count -eq 0) ($linkAgain -join ', ')
}
catch {
    $script:failed++
    Write-Host "  [FEHLER] Test abgebrochen: $($_.Exception.Message)" -ForegroundColor Red
}
finally {
    if ($sshfsProc -and -not $sshfsProc.HasExited) { Stop-Process -Id $sshfsProc.Id -Force }
    for ($i = 0; $i -lt 20 -and (Test-Path "$D\"); $i++) { Start-Sleep -Milliseconds 500 }
    if ($sshdStarted -and (Test-Path "$WorkDir\sshd.pid")) {
        Invoke-Native { & $bash -lc "kill `$(cat '$cw/sshd.pid')" } | Out-Null
    }
}

Write-Host ''
$color = if ($script:failed -eq 0) { 'Green' } else { 'Red' }
Write-Host ("Ergebnis: {0} bestanden, {1} fehlgeschlagen" -f $script:passed, $script:failed) -ForegroundColor $color
exit $script:failed
