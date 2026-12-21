#!/usr/bin/env python3
"""Prüft, ob ein sshfs.exe hängen bleibt, wenn Verbindung oder Server Ärger machen.

Startet einen vorübergehenden SFTP-Server (sshd aus Cygwin) nur auf 127.0.0.1 und
davor einen kleinen TCP-Vermittler, der die Leitung kappen, stumm schalten oder
drosseln kann. Eingebunden wird mit den Optionen des NEO SSH-Win Managers, und zwar
in einen Ordner statt auf einen Laufwerksbuchstaben: Hängt sshfs, blockiert es so
weder den Explorer noch neue PowerShell-Fenster.

Jeder Zugriff läuft in einem eigenen Prozess mit Zeitlimit. Am Ende werden nur die
selbst gestarteten Prozesse beendet. Es wird nichts installiert.
Der Rückgabewert ist die Zahl der fehlgeschlagenen Prüfungen.

Beispiele:
    python tests/hang-test.py
    python tests/hang-test.py --only abriss-schreiben handles
    python tests/hang-test.py --sshfs "C:/Program Files/SSHFS-Win/bin/sshfs.exe"
"""
import argparse
import ctypes
import getpass
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
from ctypes import wintypes

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NO_WINDOW = 0x08000000

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = wintypes.HANDLE
k32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
k32.GetProcessHandleCount.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
k32.CloseHandle.argtypes = [wintypes.HANDLE]


def handle_count(pid):
    h = k32.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
    if not h:
        return -1
    n = wintypes.DWORD()
    ok = k32.GetProcessHandleCount(h, ctypes.byref(n))
    k32.CloseHandle(h)
    return n.value if ok else -1


class Proxy:
    """TCP-Vermittler vor dem sshd: kappen, stumm schalten, drosseln."""

    def __init__(self, target_port):
        self.target = ("127.0.0.1", target_port)
        self.mute = False
        self.refuse = False  # neue Verbindungen erst nach 5 s abweisen, wie bei totem Netz
        self.rate = 0  # Byte je Sekunde und Richtung, 0 = unbegrenzt
        self.pairs = []
        self.lock = threading.Lock()
        self.srv = socket.socket()
        self.srv.bind(("127.0.0.1", 0))
        self.srv.listen(16)
        self.port = self.srv.getsockname()[1]
        threading.Thread(target=self._accept, daemon=True).start()

    def _accept(self):
        while True:
            try:
                client, _ = self.srv.accept()
            except OSError:
                return
            if self.refuse:
                threading.Timer(5, client.close).start()
                continue
            try:
                server = socket.create_connection(self.target, timeout=5)
                server.settimeout(None)
            except OSError:
                client.close()
                continue
            for s in (client, server):
                s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            client.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 65536)
            with self.lock:
                self.pairs.append((client, server))
            threading.Thread(target=self._pump, args=(client, server), daemon=True).start()
            threading.Thread(target=self._pump, args=(server, client), daemon=True).start()

    def _pump(self, src, dst):
        try:
            while True:
                size = 65536
                if self.rate:
                    size = max(1024, self.rate // 20)
                data = src.recv(size)
                if not data:
                    break
                while self.mute:
                    time.sleep(0.05)
                dst.sendall(data)
                if self.rate:
                    time.sleep(len(data) / self.rate)
        except OSError:
            pass
        for s in (src, dst):
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass

    def cut(self):
        """Alle bestehenden Verbindungen kappen, neue bleiben möglich."""
        with self.lock:
            pairs, self.pairs = self.pairs, []
        for pair in pairs:
            for s in pair:
                try:
                    s.shutdown(socket.SHUT_RDWR)
                except OSError:
                    pass
                s.close()

    def close(self):
        self.mute = False
        self.srv.close()
        self.cut()


# Zugriffe, die in einem eigenen Prozess laufen (argv[1] ist der Ordner)
OPS = {
    "write": """
import os,sys
with open(sys.argv[1]+'/gross.bin','wb',buffering=0) as f:
    for i in range(int(sys.argv[2])): f.write(os.urandom(1048576))
""",
    "read": """
import sys
with open(sys.argv[1]+'/quelle.bin','rb',buffering=0) as f:
    while f.read(1048576): pass
""",
    "small": """
import sys,os
d=sys.argv[1]+'/klein-'+sys.argv[2]; os.mkdir(d)
for i in range(int(sys.argv[3])):
    p=d+'/%d.txt'%i
    with open(p,'wb') as f: f.write(b'x'*500)
    with open(p,'rb') as f: assert f.read()==b'x'*500
""",
    "probe": """
import sys,os
p=sys.argv[1]+'/probe-'+sys.argv[2]
with open(p,'wb') as f: f.write(b'ok')
with open(p,'rb') as f: assert f.read()==b'ok'
os.remove(p); os.listdir(sys.argv[1])
""",
    "list": "import os,sys; os.listdir(sys.argv[1])",
}


class Bench:
    def __init__(self, a):
        self.a = a
        self.work = os.path.abspath(a.workdir)
        self.bash = os.path.join(a.cygwin, "bin", "bash.exe")
        self.sshd = self.fs = self.proxy = None
        self.ops = []
        self.stopped = []
        self.failed = self.passed = 0
        self.n = 0

    def check(self, name, ok, detail=""):
        if ok:
            self.passed += 1
        else:
            self.failed += 1
        print(f"  [{'OK' if ok else 'FEHLER'}] {name}" + (f"  ({detail})" if detail else ""), flush=True)
        return ok

    def cyg(self, cmd, check=True):
        r = subprocess.run([self.bash, "-lc", cmd], capture_output=True, text=True,
                           timeout=60, creationflags=NO_WINDOW)
        if check and r.returncode:
            raise RuntimeError(f"Cygwin: {cmd}\n{r.stdout}{r.stderr}")
        return r.stdout.strip()

    # --- Server ---------------------------------------------------------------------

    def start_server(self):
        if os.path.exists(self.work):
            shutil.rmtree(self.work)
        os.makedirs(self.work + "/remote")
        with open(self.work + "/remote/quelle.bin", "wb") as f:
            for _ in range(64):
                f.write(os.urandom(1 << 20))
        self.cw = cw = self.cyg(f"cygpath -u '{self.work}'")
        self.cyg(f"cd '{cw}' && ssh-keygen -q -t ed25519 -N '' -C t -f hostkey && "
                 f"ssh-keygen -q -t ed25519 -N '' -C t -f clientkey && "
                 f"cp clientkey.pub authorized_keys && chmod 600 hostkey clientkey")
        s = socket.socket()
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
        s.close()
        with open(self.work + "/sshd_config", "w", newline="\n") as f:
            f.write(f"Port {port}\nListenAddress 127.0.0.1\nHostKey {cw}/hostkey\n"
                    f"PidFile {cw}/sshd.pid\nAuthorizedKeysFile {cw}/authorized_keys\n"
                    "PubkeyAuthentication yes\nPasswordAuthentication no\n"
                    "KbdInteractiveAuthentication no\nStrictModes no\n"
                    "Subsystem sftp /usr/sbin/sftp-server\n"
                    "SshdSessionPath /usr/sbin/sshd-session\nSshdAuthPath /usr/sbin/sshd-auth\n"
                    "MaxStartups 100\n")
        self.sshd = subprocess.Popen(
            [self.bash, "-lc", f"exec /usr/sbin/sshd -D -E '{cw}/sshd.log' -f '{cw}/sshd_config'"],
            creationflags=NO_WINDOW, stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for _ in range(80):
            try:
                socket.create_connection(("127.0.0.1", port), 1).close()
                break
            except OSError:
                time.sleep(0.25)
        else:
            raise RuntimeError("sshd startet nicht, siehe sshd.log")
        self.proxy = Proxy(port)

    def sftp_servers(self):
        """Cygwin-PIDs der sftp-server, die von unserem sshd abstammen."""
        out = self.cyg(f"M=$(cat '{self.cw}/sshd.pid'); "
                       "for d in /proc/[0-9]*; do p=${d#/proc/}; "
                       "case \"$(cat $d/exename 2>/dev/null)\" in */sftp-server*) "
                       "q=$p; while [ \"$q\" -gt 1 ] 2>/dev/null; do [ $q = $M ] && echo $p; "
                       "q=$(cat /proc/$q/ppid 2>/dev/null); done;; esac; done", check=False)
        return out.split()

    def signal_sftp(self, sig):
        pids = self.sftp_servers()
        if pids:
            self.cyg(f"kill -{sig} {' '.join(pids)}", check=False)
        return pids

    # --- Einbinden ------------------------------------------------------------------

    def mount(self, sync=True, extra=()):
        self.n += 1
        self.mnt = f"{self.work}/mnt{self.n}"
        self.err = f"{self.work}/sshfs{self.n}.err"
        args = [self.a.sshfs, f"{getpass.getuser()}@127.0.0.1:{self.cw}/remote",
                self.mnt.replace("\\", "/"), f"-p{self.proxy.port}", "-ovolname=neosshfs-hang", "-f",
                "-oStrictHostKeyChecking=no", "-oUserKnownHostsFile=/dev/null", "-ologlevel=error",
                "-oreconnect", "-oServerAliveInterval=15", "-oServerAliveCountMax=3",
                "-oidmap=user", "-ouid=-1", "-ogid=-1", "-oumask=000", "-ocreate_umask=000",
                f"-oIdentityFile={self.cw}/clientkey", "-oBatchMode=yes",
                "-oPreferredAuthentications=publickey",
                "-oFileInfoTimeout=1000", "-ono_readahead", "-odcache_dir_timeout=1",
                *(["-osshfs_sync"] if sync else []), *extra, *self.a.option]
        env = dict(os.environ, PATH=os.path.dirname(self.a.sshfs) + ";" + os.environ["PATH"])
        self.errf = open(self.err, "wb")
        self.fs = subprocess.Popen(args, env=env, stdin=subprocess.DEVNULL, stdout=self.errf,
                                   stderr=self.errf, creationflags=NO_WINDOW)
        end = time.time() + 30
        while time.time() < end and self.fs.poll() is None:
            if self.op("list", limit=15) == "ok":
                return
            time.sleep(0.5)
        raise RuntimeError("Einbinden fehlgeschlagen: " + open(self.err, errors="replace").read()[-800:])

    def unmount(self):
        self.proxy.mute = False
        self.proxy.rate = 0
        if self.fs and self.fs.poll() is None:
            self.fs.kill()
            self.fs.wait(30)
        for p in self.ops:  # hängende Zugriffe enden, sobald sshfs weg ist
            try:
                p.wait(30)
            except subprocess.TimeoutExpired:
                p.kill()
        self.ops = []
        self.errf.close()
        if self.stopped:  # verwaist, sobald ihr sshd weg ist; dann findet sie niemand mehr
            self.cyg(f"kill -KILL {' '.join(self.stopped)}", check=False)
            self.stopped = []
        self.proxy.cut()

    def start_op(self, name, *args):
        p = subprocess.Popen([sys.executable, "-c", OPS[name], self.mnt, *map(str, args)],
                             stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                             stderr=subprocess.DEVNULL, creationflags=NO_WINDOW, cwd=self.work)
        self.ops.append(p)
        return p

    def finish(self, p, limit):
        try:
            return "ok" if p.wait(limit) == 0 else "Fehler"
        except subprocess.TimeoutExpired:
            return "HÄNGT"

    def op(self, name, *args, limit=20):
        return self.finish(self.start_op(name, *args), limit)

    def usable_again(self, limit):
        """Bis zu limit Sekunden immer wieder zugreifen; Ergebnis und Dauer."""
        t0 = time.time()
        res = "Fehler"
        while time.time() - t0 < limit:
            res = self.op("probe", int(time.time() * 1000), limit=max(1, limit - (time.time() - t0)))
            if res != "Fehler" or self.fs.poll() is not None:
                break
            time.sleep(1)
        if self.fs.poll() is not None:
            res = f"sshfs beendet ({self.fs.returncode})"
        return res, time.time() - t0

    # --- Prüfungen ------------------------------------------------------------------

    def drop(self, name, op):
        """Verbindung mehrmals mitten in einer Übertragung kappen."""
        self.mount()
        try:
            for i in range(self.a.rounds):
                self.proxy.rate = 4_000_000
                p = self.start_op(op, 64)
                time.sleep(1.0 + 0.13 * i)
                running = p.poll() is None
                self.proxy.cut()
                self.proxy.rate = 0
                first = self.finish(p, 40)
                res, sec = self.usable_again(40) if first != "HÄNGT" else ("HÄNGT", 0)
                if first == "HÄNGT" or res != "ok":
                    self.check(name, False, f"Runde {i + 1}: Übertragung {first}, danach {res}")
                    return
            self.check(name, True, f"{self.a.rounds} Abrisse, zuletzt nach {sec:.1f} s wieder nutzbar"
                       + ("" if running else ", Übertragung war schon fertig"))
        finally:
            self.unmount()

    def t_abriss_schreiben(self):
        self.drop("Abriss beim Schreiben (Optionen des Managers)", "write")

    def t_abriss_lesen(self):
        self.drop("Abriss beim Lesen (Optionen des Managers)", "read")

    def t_stumm(self):
        """Leitung tot, ohne dass es jemand merkt: Keepalive muss greifen (3 x 15 s)."""
        self.mount()
        try:
            self.proxy.rate = 4_000_000
            p = self.start_op("write", 64)
            time.sleep(2)
            running = p.poll() is None
            self.proxy.mute = True
            t0 = time.time()
            first = self.finish(p, 75)
            held = time.time() - t0
            self.proxy.cut()
            self.proxy.mute = False
            self.proxy.rate = 0
            res, sec = self.usable_again(40)
            self.check("Stumme Leitung (Keepalive)", running and first != "HÄNGT" and res == "ok",
                       f"Übertragung {first} nach {held:.0f} s, danach {res} nach {sec:.1f} s")
        finally:
            self.unmount()

    def t_server_haengt(self):
        """sshd lebt und beantwortet Keepalives, aber der sftp-server antwortet nicht."""
        self.mount()
        try:
            self.op("probe", 0)
            stopped = self.stopped = self.signal_sftp("STOP")
            t0 = time.time()
            p = self.start_op("list")
            q = self.start_op("probe", 1)
            first = self.finish(p, self.a.stall_limit)
            second = self.finish(q, max(1, self.a.stall_limit - (time.time() - t0)))
            sec = time.time() - t0
            res = self.usable_again(40)[0] if "HÄNGT" not in (first, second) else "HÄNGT"
            self.check("SFTP-Server antwortet nicht mehr", bool(stopped) and res == "ok",
                       f"{len(stopped)} angehalten, Zugriffe {first}/{second} nach {sec:.0f} s, danach {res}")
        finally:
            self.unmount()

    def t_leerlauf(self):
        """Ohne offene Anfragen darf der Wächter die Verbindung nicht anfassen."""
        self.mount(extra=("-orequest_timeout=5",))
        try:
            self.op("small", "a", 20)
            self.op("list")
            before = self.sftp_servers()
            time.sleep(20)
            after = self.sftp_servers()
            self.check("Leerlauf: Verbindung bleibt bestehen", bool(before) and before == after,
                       f"{before} -> {after}")
        finally:
            self.unmount()

    def t_kein_netz(self):
        """Server nicht erreichbar: Zugriffe müssen zügig scheitern, danach geht es weiter."""
        self.mount()
        try:
            self.op("probe", 0)
            self.proxy.refuse = True
            self.proxy.cut()
            t0 = time.time()
            procs = [self.start_op("probe", i) for i in range(1, 13)]
            res = [self.finish(p, max(1, 60 - (time.time() - t0))) for p in procs]
            sec = time.time() - t0
            self.proxy.refuse = False
            again, wait = self.usable_again(40)
            self.check("Server nicht erreichbar, 12 Zugriffe zugleich",
                       "HÄNGT" not in res and again == "ok",
                       f"alle beendet nach {sec:.0f} s, danach {again} nach {wait:.1f} s")
        finally:
            self.proxy.refuse = False
            self.unmount()

    def t_langsam(self):
        """Langsam ist nicht hängend: Eine zähe Leitung darf nicht abgebrochen werden."""
        for label, sync in (("Optionen des Managers", True), ("ohne sshfs_sync", False)):
            self.mount(sync=sync)
            try:
                self.proxy.rate = 100_000
                t0 = time.time()
                first = self.op("write", 6, limit=240)
                sec = time.time() - t0
                # ohne sshfs_sync schreibt sshfs nach dem Schließen noch zu Ende
                for _ in range(60):
                    size = os.path.getsize(self.work + "/remote/gross.bin")
                    if size == 6 << 20:
                        break
                    time.sleep(1)
                self.check(f"Langsame Leitung, 100 kB/s ({label})",
                           first == "ok" and size == 6 << 20 and self.fs.poll() is None,
                           f"{first} nach {sec:.0f} s, {size} Byte angekommen")
            finally:
                self.unmount()

    def t_handles(self):
        """Viele kleine Dateien dürfen keine Handles liegen lassen."""
        self.mount()
        try:
            self.op("small", "warm", 50, limit=120)
            h0 = handle_count(self.fs.pid)
            t0 = time.time()
            first = self.op("small", "x", self.a.files, limit=self.a.files * 0.2 + 300)
            sec = time.time() - t0
            time.sleep(3)
            h1 = handle_count(self.fs.pid)
            pids = self.sftp_servers()
            fds = [int(self.cyg(f"ls /proc/{p}/fd | wc -l", check=False) or -1) for p in pids]
            self.check(f"{self.a.files} kleine Dateien: Handles in sshfs.exe",
                       first == "ok" and h1 - h0 < 200, f"{first} in {sec:.0f} s, {h0} -> {h1}")
            self.check("Offene Dateien im SFTP-Server", bool(fds) and max(fds) < 50, f"{fds}")
            self.proxy.cut()
            res, sec = self.usable_again(120)
            self.check("Wiederverbinden nach vielen Dateien", res == "ok" and sec < 10,
                       f"{res} nach {sec:.1f} s")
        finally:
            self.unmount()

    def t_robocopy(self):
        """Wie im Alltag: Robocopy mit vielen kleinen Dateien und Abrissen dazwischen."""
        src = self.work + "/robo"
        os.makedirs(src)
        for i in range(self.a.files):
            os.makedirs(f"{src}/{i // 100}", exist_ok=True)
            with open(f"{src}/{i // 100}/{i}.txt", "wb") as f:
                f.write(os.urandom(200 + i % 3000))
        self.mount()
        try:
            dst = self.mnt + "/robo"
            p = subprocess.Popen(["robocopy", os.path.normpath(src), os.path.normpath(dst), "/E", "/MT:8",
                                  "/R:20", "/W:1", "/NFL", "/NDL", "/NJH", "/NP"],
                                 stdin=subprocess.DEVNULL, stdout=open(self.work + "/robocopy.log", "wb"),
                                 stderr=subprocess.STDOUT, creationflags=NO_WINDOW)
            self.ops.append(p)
            cuts = 0
            t0 = time.time()
            while p.poll() is None and time.time() - t0 < 600:
                time.sleep(4)
                if p.poll() is None and cuts < 5:
                    self.proxy.cut()
                    cuts += 1
            done = p.poll()
            n = sum(len(f) for _, _, f in os.walk(self.work + "/remote/robo"))
            self.check("Robocopy mit Abrissen", done is not None and done < 8 and n == self.a.files,
                       f"{'HÄNGT' if done is None else 'Ende ' + str(done)}, {cuts} Abrisse, "
                       f"{n} von {self.a.files} Dateien, {time.time() - t0:.0f} s")
        finally:
            self.unmount()

    def stop(self):
        if self.proxy:
            self.proxy.close()
        if self.sshd:
            self.signal_sftp("KILL")
            self.cyg(f"kill $(cat '{self.cw}/sshd.pid')", check=False)
            try:
                self.sshd.wait(10)
            except subprocess.TimeoutExpired:
                self.sshd.kill()


TESTS = ["abriss_schreiben", "abriss_lesen", "stumm", "server_haengt", "kein_netz", "leerlauf", "langsam", "handles", "robocopy"]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--sshfs", default=os.path.join(ROOT, ".build", "x64", "root", "bin", "sshfs.exe"))
    ap.add_argument("--cygwin", default=r"C:\tools\cygwin")
    ap.add_argument("--workdir", default=os.path.join(tempfile.gettempdir(), "neosshfs-hang"))
    ap.add_argument("--only", nargs="+", choices=[t.replace("_", "-") for t in TESTS])
    ap.add_argument("--files", type=int, default=1000, help="Zahl der kleinen Dateien")
    ap.add_argument("--rounds", type=int, default=5, help="Abrisse je Prüfung")
    ap.add_argument("--stall-limit", type=int, default=90, help="Zeitlimit für den hängenden Server")
    ap.add_argument("--option", action="append", default=[], help="zusätzliche sshfs-Option, z. B. --option=-oX=1")
    a = ap.parse_args()
    a.sshfs = os.path.abspath(a.sshfs)
    sys.stdout.reconfigure(encoding="utf-8")
    b = Bench(a)
    print(f"Hänger-Test: {a.sshfs}", flush=True)
    try:
        b.start_server()
        for t in TESTS:
            if a.only and t.replace("_", "-") not in a.only:
                continue
            try:
                getattr(b, "t_" + t)()
            except Exception as e:
                b.check(t, False, f"{type(e).__name__}: {e}")
    finally:
        b.stop()
    print(f"{b.passed} bestanden, {b.failed} fehlgeschlagen", flush=True)
    return b.failed


if __name__ == "__main__":
    sys.exit(main())
