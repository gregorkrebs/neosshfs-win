/**
 * sshfs-win.c
 *
 * Copyright 2015-2021 Bill Zissimopoulos
 */
/*
 * This file is part of SSHFS-Win.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <assert.h>
#include <fcntl.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <time.h>
#include <sys/cygwin.h>
#include <sys/stat.h>
#include <sys/wait.h>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <sddl.h>
#include <aclapi.h>

static char *sshfs = "/usr/bin/sshfs.exe";
static char *ssh = "/usr/bin/ssh.exe";
static char *ssh_keygen = "/usr/bin/ssh-keygen.exe";
static char *ssh_keyscan = "/usr/bin/ssh-keyscan.exe";

/* exit codes of "sshfs-win svc" (NEO), besides the usage error 2 and those of sshfs */
#define RC_HOSTKEY_CHANGED              11  /* the server's host key differs from the known one */
#define RC_LOCUSER_REFUSED              12  /* [LOCUSER=] names another user than the requesting one */
#define RC_HOSTKEY_STORE                13  /* the host key folder is missing or not safe to use */

#if 0
#define execve pr_execv
static void pr_execv(const char *path, char *argv[], ...)
{
    fprintf(stderr, "%s\n", path);
    for (; 0 != *argv; argv++)
        fprintf(stderr, "    %s\n", *argv);
}
#endif

static void usage(void)
{
    fprintf(stderr,
        "usage: sshfs-win cmd SSHFS_COMMAND_LINE\n"
        "    SSHFS_COMMAND_LINE  command line to pass to sshfs\n"
        "\n"
        "usage: sshfs-win svc PREFIX X: [LOCUSER] [SSHFS_OPTIONS]\n"
        "    PREFIX              Windows UNC prefix (note single backslash)\n"
        "                        \\sshfs[.SUFFIX]\\[LOCUSER=]REMUSER@HOST[!PORT][\\PATH]\n"
        "                        \\sshfs[.SUFFIX]\\alias[\\PATH]\n"
        "                        sshfs: remote user home dir\n"
        "                        sshfs.r: remote root dir\n"
        "                        sshfs.k: remote user home dir with key authentication\n"
        "                        sshfs.kr: remote root dir with key authentication\n"
        "    LOCUSER             local user (DOMAIN+USERNAME)\n"
        "    REMUSER             remote user\n"
        "    HOST                remote host\n"
        "    PORT                remote port\n"
        "    PATH                remote path (relative to remote home or root)\n"
        "    X:                  mount drive\n"
        "    SSHFS_OPTIONS       additional options to pass to SSHFS\n"
        "\n"
        "usage: sshfs-win hostkey list [--json]\n"
        "       sshfs-win hostkey accept HOST[:PORT] [--fingerprint SHA256:...]\n"
        "       sshfs-win hostkey reject HOST[:PORT]\n"
        "    A mount through a \\sshfs path is refused while the server's host key\n"
        "    differs from the known one. list shows these changes for the current\n"
        "    user, accept trusts the new key from now on, reject drops the request.\n"
        "    Without a terminal, accept needs the --fingerprint that you checked.\n"
        "    --json prints the list for programs.\n");
    exit(2);
}

static void concat_argv(char *dst[], char *src[])
{
    for (; 0 != *dst; dst++)
        ;
    for (; 0 != (*dst = *src); dst++, src++)
        ;
}

static void opt_escape(const char *opt, char *escaped, size_t size)
{
    const char *p = opt;
    char *q = escaped, *endq = escaped + size;
    for (; *p; p++)
    {
        size_t need = (',' == *p || '\\' == *p) ? 2 : 1;
        /* keep room for the escaped char(s) plus the terminating NUL */
        if ((size_t)(endq - q) <= need)
            break;
        if (2 == need)
            *q++ = '\\';
        *q++ = *p;
    }
    *q = '\0';
}

static uint32_t reg_get(const char *cls, const char *name)
{
    char regpath[256];
    int regfd;
    uint32_t value = -1;

    snprintf(regpath, sizeof regpath,
        "/proc/registry32/HKEY_LOCAL_MACHINE/Software/WinFsp/Services/%s/%s", cls, name);

    regfd = open(regpath, O_RDONLY);
    if (-1 != regfd)
    {
        if (sizeof value != read(regfd, &value, sizeof value))
            value = -1;
        close(regfd);
    }

    return value;
}

static int fixenv_and_execv(const char *path, char **argv)
{
    static char *default_environ[] = { "PATH=/bin", 0 };
    extern char **environ;
    char **oldenv, **oldp;
    char **newenv, **newp;
    size_t len, siz;
    int res;

    oldenv = environ;

    siz = 0;
    for (oldp = oldenv; *oldp; oldp++)
    {
        if (0 == strncmp(*oldp, "PATH=", 5))
        {
            len = strlen(*oldp + 5);
            siz += len + sizeof "PATH=/usr/bin:";
        }
        else
        {
            len = strlen(*oldp);
            siz += len + 1;
        }
    }
    oldp++;

    newenv = malloc((oldp - oldenv) * sizeof(char *) + siz);
    if (0 != newenv)
    {
        siz = (oldp - oldenv) * sizeof(char *);
        for (oldp = oldenv, newp = newenv; *oldp; oldp++, newp++)
        {
            *newp = (char *)newenv + siz;
            if (0 == strncmp(*oldp, "PATH=", 5))
            {
                len = strlen(*oldp + 5);
                siz += len + sizeof "PATH=/usr/bin:";
                memcpy(*newp, "PATH=/usr/bin:", sizeof "PATH=/usr/bin:" - 1);
                memcpy(*newp + sizeof "PATH=/usr/bin:" - 1, *oldp + 5, len + 1);
            }
            else
            {
                len = strlen(*oldp);
                siz += len + 1;
                memcpy(*newp, *oldp, len + 1);
            }
        }
        *newp = 0;
    }
    else
    {
        newenv = default_environ;
        newp = newenv + 1;
    }

#if 1
    res = execve(path, argv, newenv);
#else
    char **p;
    for (p = newenv; *p; p++)
        printf("%s\n", *p);
    assert(newp == p);
#endif

    if (newenv != default_environ)
        free(newenv);

    return res;
}

/*
 * NEO SSHFS-Win: host key verification for the \\sshfs paths.
 *
 * The WinFsp launcher runs "sshfs-win svc" as LocalSystem. Host keys are checked
 * against two files:
 * - %ProgramData%\SSHFS-Win\hostkeys\SID\known_hosts: keys remembered on the first
 *   connection to a server; only LocalSystem and administrators can write it.
 * - ~/.ssh/known_hosts of the user: only read here. "sshfs-win hostkey accept", run
 *   as that user, writes the keys that the user confirmed into it.
 * So LocalSystem never writes to a place that a user controls.
 *
 * Before sshfs starts, ssh connects once without logging in to check the key. If the
 * key has changed, the mount is refused (RC_HOSTKEY_CHANGED), the new key is kept as
 * a request next to the per-user known_hosts and an event is logged. The user decides
 * with "sshfs-win hostkey list|accept|reject" (or a front end that runs it).
 */

#define STORE_SDDL                      "D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;;0x1200a9;;;BU)"
#define STORE_USER_SDDL                 "D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;0x1200a9;;;%s)(A;OICI;SD;;;%s)"
#define STORE_DEFAULT_SDDL              "D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)"
#define PENDING_PREFIX                  "pending-"

struct pending
{
    char name[320], prefix[1024], drive[16], time[64], known[1024], newkey[256], keyline[16384];
};

static void trim(char *s)
{
    size_t n = strlen(s);
    while (0 < n && isspace((unsigned char)s[n - 1]))
        s[--n] = '\0';
}

static void lowercase(char *s)
{
    for (; *s; s++)
        *s = tolower((unsigned char)*s);
}

static int contains_nocase(const char *s, const char *sub)
{
    size_t n = strlen(sub);
    for (; *s; s++)
        if (0 == strncasecmp(s, sub, n))
            return 1;
    return 0;
}

/* run a program with stdout and stderr captured; returns its exit code or -1 */
static int run_capture(char *argv[], char *out, size_t outsize, int timeout)
{
    int fds[2], status, nullfd;
    size_t len = 0;
    time_t deadline;
    pid_t pid, r;

    out[0] = '\0';
    if (0 != pipe(fds))
        return -1;
    pid = fork();
    if (-1 == pid)
    {
        close(fds[0]);
        close(fds[1]);
        return -1;
    }
    if (0 == pid)
    {
        nullfd = open("/dev/null", O_RDONLY);
        if (-1 != nullfd)
            dup2(nullfd, 0);
        dup2(fds[1], 1);
        dup2(fds[1], 2);
        close(fds[0]);
        close(fds[1]);
        fixenv_and_execv(argv[0], argv);
        _exit(127);
    }
    close(fds[1]);

    deadline = time(0) + timeout;
    for (;;)
    {
        struct pollfd pfd = { fds[0], POLLIN, 0 };
        char buf[4096];
        ssize_t n;
        int left = (int)(deadline - time(0)), res;
        if (0 >= left)
            break;
        res = poll(&pfd, 1, left * 1000);
        if (-1 == res && EINTR == errno)
            continue;
        if (0 >= res)
            break;
        n = read(fds[0], buf, sizeof buf);
        if (0 >= n)
            break;
        if (len + 1 < outsize)
        {
            size_t c = (size_t)n < outsize - 1 - len ? (size_t)n : outsize - 1 - len;
            memcpy(out + len, buf, c);
            len += c;
        }
    }
    close(fds[0]);
    out[len] = '\0';

    for (;;)
    {
        r = waitpid(pid, &status, WNOHANG);
        if (pid == r)
            return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        if (-1 == r && EINTR != errno)
            return -1;
        if (time(0) >= deadline)
        {
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            return -1;
        }
        usleep(50000);
    }
}

/* a Cygwin user name (DOMAIN+USER) the way Windows shows it (DOMAIN\USER) */
static const char *win_user(const char *user, char *buf, size_t size)
{
    char *p;

    snprintf(buf, size, "%s", 0 != user ? user : "?");
    for (p = buf; *p; p++)
        if ('+' == *p)
            *p = '\\';
    return buf;
}

/* write to stderr and to the Windows event log (Application, source SSHFS-Win) */
static void event_log(const char *type, int id, const char *fmt, ...)
{
    char msg[1024], exe[MAX_PATH], exe_posix[MAX_PATH], idstr[16], out[1024];
    const char *root;
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    fprintf(stderr, "sshfs-win: %s\n", msg);

    root = getenv("SYSTEMROOT");
    if (0 == root || '\0' == root[0])
        root = getenv("SystemRoot");
    if (0 == root || '\0' == root[0])
        root = "C:\\Windows";
    snprintf(exe, sizeof exe, "%s\\System32\\eventcreate.exe", root);
    if (0 != cygwin_conv_path(CCP_WIN_A_TO_POSIX | CCP_ABSOLUTE, exe, exe_posix, sizeof exe_posix))
        return;
    snprintf(idstr, sizeof idstr, "%d", id);
    char *argv[] =
    {
        exe_posix, "/T", (char *)type, "/ID", idstr, "/L", "APPLICATION", "/SO", "SSHFS-Win",
        "/D", msg, 0
    };
    run_capture(argv, out, sizeof out, 15);
}

/* the Windows SID of a user: Cygwin puts it at the end of pw_gecos ("U-DOMAIN\user,S-1-...") */
static int sid_of(const struct passwd *pw, char *sid, size_t size)
{
    const char *p, *comma;
    size_t n;

    if (0 == pw || 0 == pw->pw_gecos)
        return -1;
    comma = strrchr(pw->pw_gecos, ',');
    p = strstr(0 != comma ? comma : pw->pw_gecos, "S-1-");
    if (0 == p)
        return -1;
    n = strspn(p, "S0123456789-");
    if (5 > n || size <= n || '\0' != p[n])
        return -1;
    memcpy(sid, p, n);
    sid[n] = '\0';
    return 0;
}

/*
 * Create a folder with the given security descriptor, or check one that exists: it must
 * be a real folder (no link) that belongs to LocalSystem or Administrators.
 * Returns 0 if usable, 1 if it does not exist (create == 0 only), -1 if not safe.
 */
static int secure_dir(const char *path, const char *sddl, int create)
{
    SECURITY_ATTRIBUTES sa;
    PSECURITY_DESCRIPTOR sd = 0;
    PSID owner = 0;
    DWORD attr, err;
    int res;

    if (create)
    {
        memset(&sa, 0, sizeof sa);
        sa.nLength = sizeof sa;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorA(sddl, SDDL_REVISION_1,
            &sa.lpSecurityDescriptor, 0))
            return -1;
        res = CreateDirectoryA(path, &sa);
        err = GetLastError();
        LocalFree(sa.lpSecurityDescriptor);
        if (res)
            return 0;
        if (ERROR_ALREADY_EXISTS != err)
            return -1;
    }

    attr = GetFileAttributesA(path);
    if (INVALID_FILE_ATTRIBUTES == attr)
        return create ? -1 : 1;
    if (0 == (attr & FILE_ATTRIBUTE_DIRECTORY) || 0 != (attr & FILE_ATTRIBUTE_REPARSE_POINT))
        return -1;
    if (ERROR_SUCCESS != GetNamedSecurityInfoA((LPSTR)path, SE_FILE_OBJECT,
        OWNER_SECURITY_INFORMATION, &owner, 0, 0, 0, &sd))
        return -1;
    res = IsWellKnownSid(owner, WinLocalSystemSid) ||
        IsWellKnownSid(owner, WinBuiltinAdministratorsSid) ? 0 : -1;
    LocalFree(sd);
    return res;
}

/* %ProgramData%\SSHFS-Win\hostkeys\SID (or \default without a SID), as a Cygwin path */
static int open_store(const char *sid, int create, char *store, size_t size)
{
    char data[MAX_PATH], hostkeys[MAX_PATH], user[MAX_PATH], sddl[512];
    const char *pd;
    int res;

    pd = getenv("ProgramData");
    if (0 == pd || '\0' == pd[0])
        pd = getenv("PROGRAMDATA");
    if (0 == pd || '\0' == pd[0])
        pd = "C:\\ProgramData";
    /* never work on a shortened path */
    if (sizeof data <= (size_t)snprintf(data, sizeof data, "%s\\SSHFS-Win", pd) ||
        sizeof hostkeys <= (size_t)snprintf(hostkeys, sizeof hostkeys, "%s\\hostkeys", data) ||
        sizeof user <= (size_t)snprintf(user, sizeof user, "%s\\%s", hostkeys, 0 != sid ? sid : "default"))
        return -1;
    if (0 != sid)
        snprintf(sddl, sizeof sddl, STORE_USER_SDDL, sid, sid);
    else
        snprintf(sddl, sizeof sddl, "%s", STORE_DEFAULT_SDDL);

    if (0 != (res = secure_dir(data, STORE_SDDL, create)) ||
        0 != (res = secure_dir(hostkeys, STORE_SDDL, create)) ||
        0 != (res = secure_dir(user, sddl, create)))
        return res;
    if (0 != cygwin_conv_path(CCP_WIN_A_TO_POSIX | CCP_ABSOLUTE, user, store, size))
        return -1;
    return 0;
}

/* the host name, port and known_hosts name that ssh uses for USER@HOST (or an ssh alias) */
static void ssh_resolve(const char *userhost, const char *port,
    char *host, size_t hostsize, char *rport, size_t rportsize, char *name, size_t namesize)
{
    char out[16384], alias[256] = "", *line, *save;
    char *argv[8];
    const char *at = strrchr(userhost, '@');
    int argc = 0;

    snprintf(host, hostsize, "%s", 0 != at ? at + 1 : userhost);
    snprintf(rport, rportsize, "%s", 0 != port ? port : "22");

    argv[argc++] = ssh;
    argv[argc++] = "-G";
    if (0 != port)
    {
        argv[argc++] = "-p";
        argv[argc++] = (char *)port;
    }
    argv[argc++] = (char *)userhost;
    argv[argc] = 0;
    if (0 == run_capture(argv, out, sizeof out, 15))
        for (line = strtok_r(out, "\n", &save); 0 != line; line = strtok_r(0, "\n", &save))
        {
            trim(line);
            if (0 == strncmp(line, "hostname ", 9))
                snprintf(host, hostsize, "%s", line + 9);
            else if (0 == strncmp(line, "port ", 5))
                snprintf(rport, rportsize, "%s", line + 5);
            else if (0 == strncmp(line, "hostkeyalias ", 13) && 0 != strcmp(line + 13, "none"))
                snprintf(alias, sizeof alias, "%s", line + 13);
        }

    if ('\0' != alias[0])
        snprintf(name, namesize, "%s", alias);
    else if (0 == strcmp(rport, "22"))
        snprintf(name, namesize, "%s", host);
    else
        snprintf(name, namesize, "[%s]:%s", host, rport);
    lowercase(name);
}

/* the SHA256 fingerprint of the (first) key in a known_hosts style file */
static int key_fingerprint(const char *file, char *fp, size_t size)
{
    char out[4096], *p;
    char *argv[] = { ssh_keygen, "-l", "-f", (char *)file, 0 };
    size_t n;

    fp[0] = '\0';
    if (0 != run_capture(argv, out, sizeof out, 15) || 0 == (p = strstr(out, "SHA256:")))
        return -1;
    n = strcspn(p, " \t\r\n");
    if (size <= n)
        return -1;
    memcpy(fp, p, n);
    fp[n] = '\0';
    return 0;
}

/* append the fingerprints stored for NAME in FILE to LIST */
static void known_fingerprints(const char *name, const char *file, char *list, size_t size)
{
    char out[8192], fp[160], *p;
    char *argv[] = { ssh_keygen, "-l", "-F", (char *)name, "-f", (char *)file, 0 };
    size_t n, len;

    if (0 != access(file, R_OK) || 0 != run_capture(argv, out, sizeof out, 15))
        return;
    for (p = out; 0 != (p = strstr(p, "SHA256:")); p += n)
    {
        n = strcspn(p, " \t\r\n");
        if (sizeof fp <= n)
            continue;
        memcpy(fp, p, n);
        fp[n] = '\0';
        len = strlen(list);
        if (0 == strstr(list, fp) && len + n + 3 < size)
            snprintf(list + len, size - len, "%s%s", 0 != len ? ", " : "", fp);
    }
}

/*
 * Cygwin gives new files an ACL that maps the POSIX mode; reset it, so that a file in
 * the store takes the permissions of its folder (the user may read and delete it).
 */
static int inherit_acl(const char *path)
{
    char winpath[MAX_PATH];
    ACL acl;

    if (0 != cygwin_conv_path(CCP_POSIX_TO_WIN_A | CCP_ABSOLUTE, path, winpath, sizeof winpath) ||
        !InitializeAcl(&acl, sizeof acl, ACL_REVISION) ||
        ERROR_SUCCESS != SetNamedSecurityInfoA(winpath, SE_FILE_OBJECT,
            DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION, 0, 0, &acl, 0))
        return -1;
    return 0;
}

static void pending_path(const char *store, const char *name, char *path, size_t size)
{
    char safe[320], *p;

    snprintf(safe, sizeof safe, "%s", name);
    for (p = safe; *p; p++)
        if (!isalnum((unsigned char)*p) && '.' != *p && '-' != *p)
            *p = '_';
    snprintf(path, size, "%s/" PENDING_PREFIX "%s", store, safe);
}

/*
 * Check the host key before sshfs starts. Returns 0 to go on with the mount (key known,
 * remembered on first contact, or another problem that sshfs then reports itself) or
 * RC_HOSTKEY_CHANGED if the mount must be refused.
 */
static int check_host_key(const char *userhost, const char *port, const char *store,
    const char *user_kh, const char *prefix, const char *drive, const char *locuser)
{
    static char out[32768], scan[32768], keyline[16384];
    char host[256], rport[16], name[320], knownhosts[2048], ktype[32], newfp[160], fp[160];
    char known[1024] = "", path[MAX_PATH + 400], tmp[MAX_PATH + 64], when[64], exe[MAX_PATH];
    char who[256];
    char *argv[48], *line, *save;
    const char *f;
    int argc = 0;
    size_t n;
    time_t now;
    FILE *file;

    ssh_resolve(userhost, port, host, sizeof host, rport, sizeof rport, name, sizeof name);
    if (0 != user_kh)
        snprintf(knownhosts, sizeof knownhosts,
            "UserKnownHostsFile=\"%s/known_hosts\" \"%s\"", store, user_kh);
    else
        snprintf(knownhosts, sizeof knownhosts,
            "UserKnownHostsFile=\"%s/known_hosts\"", store);

    /* connect once without logging in: host key verification comes before authentication */
    argv[argc++] = ssh;
    argv[argc++] = "-T";
    argv[argc++] = "-x";
    argv[argc++] = "-a";
    argv[argc++] = "-oBatchMode=yes";
    argv[argc++] = "-oStrictHostKeyChecking=accept-new";
    argv[argc++] = "-o";
    argv[argc++] = knownhosts;
    argv[argc++] = "-oCheckHostIP=no";
    argv[argc++] = "-oUpdateHostKeys=no";
    argv[argc++] = "-oConnectTimeout=10";
    argv[argc++] = "-oPubkeyAuthentication=no";
    argv[argc++] = "-oPasswordAuthentication=no";
    argv[argc++] = "-oKbdInteractiveAuthentication=no";
    argv[argc++] = "-oHostbasedAuthentication=no";
    argv[argc++] = "-oGSSAPIAuthentication=no";
    if (0 != port)
    {
        argv[argc++] = "-p";
        argv[argc++] = (char *)port;
    }
    argv[argc++] = (char *)userhost;
    argv[argc++] = "exit";
    argv[argc] = 0;
    run_capture(argv, out, sizeof out, 60);
    snprintf(path, sizeof path, "%s/known_hosts", store);
    if (0 == access(path, F_OK))
        inherit_acl(path);                  /* only SYSTEM, Administrators and the user */
    if (0 == strstr(out, "Host key verification failed"))
        return 0;

    if (0 != cygwin_conv_path(CCP_POSIX_TO_WIN_A | CCP_ABSOLUTE, "/usr/bin/sshfs-win.exe", exe, sizeof exe))
        snprintf(exe, sizeof exe, "sshfs-win.exe");

    f = strstr(out, "The fingerprint for the ");
    if (0 == strstr(out, "REMOTE HOST IDENTIFICATION HAS CHANGED") || 0 == f ||
        2 != sscanf(f, "The fingerprint for the %31s key sent by the remote host is %159s", ktype, newfp))
    {
        line = strstr(out, "Host key verification failed");
        event_log("WARNING", RC_HOSTKEY_CHANGED,
            "The host key of %s could not be verified, so the drive %s (%s) was not mounted for %s. ssh: %.300s",
            name, drive, prefix, win_user(locuser, who, sizeof who), line);
        return RC_HOSTKEY_CHANGED;
    }
    n = strlen(newfp);
    if (0 < n && '.' == newfp[n - 1])
        newfp[n - 1] = '\0';
    snprintf(path, sizeof path, "%s/known_hosts", store);
    known_fingerprints(name, path, known, sizeof known);
    if (0 != user_kh)
        known_fingerprints(name, user_kh, known, sizeof known);

    /* fetch the new key itself; it must be the one that ssh was shown */
    keyline[0] = '\0';
    {
        char *sargv[] = { ssh_keyscan, "-T", "10", "-p", rport, host, 0 };
        run_capture(sargv, scan, sizeof scan, 30);
    }
    snprintf(tmp, sizeof tmp, "%s/.scan-%d", store, (int)getpid());
    for (line = strtok_r(scan, "\n", &save); 0 != line && '\0' == keyline[0];
        line = strtok_r(0, "\n", &save))
    {
        char type[64], key[16000];
        trim(line);
        if ('#' == line[0] || 2 != sscanf(line, "%*s %63s %15999s", type, key))
            continue;
        file = fopen(tmp, "w");
        if (0 == file)
            break;
        fprintf(file, "%s %s %s\n", name, type, key);
        fclose(file);
        if (0 == key_fingerprint(tmp, fp, sizeof fp) && 0 == strcmp(fp, newfp))
            snprintf(keyline, sizeof keyline, "%s %s %s", name, type, key);
    }
    unlink(tmp);
    if ('\0' == keyline[0])
    {
        event_log("WARNING", RC_HOSTKEY_CHANGED,
            "The host key of %s has changed (known: %s, new: %s %s), so the drive %s (%s) was not mounted for %s. "
            "The new key could not be read a second time, so it was not kept for a decision.",
            name, known, newfp, ktype, drive, prefix, win_user(locuser, who, sizeof who));
        return RC_HOSTKEY_CHANGED;
    }

    /* keep the request for "sshfs-win hostkey" */
    now = time(0);
    strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", localtime(&now));
    pending_path(store, name, path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s/.pending-%d", store, (int)getpid());
    file = fopen(tmp, "w");
    if (0 != file)
    {
        fprintf(file,
            "# sshfs-win: the host key of this server has changed; see \"sshfs-win hostkey list\"\n"
            "# name: %s\n"
            "# prefix: %s\n"
            "# drive: %s\n"
            "# time: %s\n"
            "# known: %s\n"
            "# new: %s (%s)\n"
            "%s\n",
            name, prefix, drive, when, known, newfp, ktype, keyline);
        if (0 != fclose(file) || 0 != inherit_acl(tmp) || 0 != rename(tmp, path))
            unlink(tmp);
    }

    event_log("WARNING", RC_HOSTKEY_CHANGED,
        "The host key of %s has changed, so the drive %s (%s) was not mounted for %s. "
        "Known key: %s. New key: %s (%s). "
        "If you know why the key changed (for example, the server was reinstalled), accept it as that user with: "
        "\"%s\" hostkey accept %s",
        name, drive, prefix, win_user(locuser, who, sizeof who), known, newfp, ktype, exe, name);
    return RC_HOSTKEY_CHANGED;
}

static int pending_load(const char *path, struct pending *pd)
{
    static char line[16384];
    FILE *file;

    memset(pd, 0, sizeof *pd);
    file = fopen(path, "r");
    if (0 == file)
        return -1;
    while (0 != fgets(line, sizeof line, file))
    {
        trim(line);
        if (0 == strncmp(line, "# name: ", 8))
            snprintf(pd->name, sizeof pd->name, "%s", line + 8);
        else if (0 == strncmp(line, "# prefix: ", 10))
            snprintf(pd->prefix, sizeof pd->prefix, "%s", line + 10);
        else if (0 == strncmp(line, "# drive: ", 9))
            snprintf(pd->drive, sizeof pd->drive, "%s", line + 9);
        else if (0 == strncmp(line, "# time: ", 8))
            snprintf(pd->time, sizeof pd->time, "%s", line + 8);
        else if (0 == strncmp(line, "# known: ", 9))
            snprintf(pd->known, sizeof pd->known, "%s", line + 9);
        else if (0 == strncmp(line, "# new: ", 7))
            snprintf(pd->newkey, sizeof pd->newkey, "%s", line + 7);
        else if ('#' != line[0] && '\0' != line[0] && '\0' == pd->keyline[0])
            snprintf(pd->keyline, sizeof pd->keyline, "%s", line);
    }
    fclose(file);
    return '\0' != pd->name[0] && '\0' != pd->keyline[0] ? 0 : -1;
}

static void json_string(const char *s, size_t n)
{
    putchar('"');
    for (; 0 < n && *s; s++, n--)
    {
        unsigned char c = (unsigned char)*s;
        if ('"' == c || '\\' == c)
            printf("\\%c", c);
        else if (0x20 > c)
            printf("\\u%04x", c);
        else
            putchar(c);
    }
    putchar('"');
}

/* one request for programs: "known" is a list, "new" is split into fingerprint and type */
static void json_pending(const struct pending *pd)
{
    const char *p, *q;
    int first;

    printf("{\"name\":");
    json_string(pd->name, (size_t)-1);
    printf(",\"mount\":");
    json_string(pd->prefix, (size_t)-1);
    printf(",\"drive\":");
    json_string(pd->drive, (size_t)-1);
    printf(",\"since\":");
    json_string(pd->time, (size_t)-1);
    printf(",\"known\":[");
    for (p = pd->known, first = 1; '\0' != *(p += strspn(p, ", ")); p = q, first = 0)
    {
        q = p + strcspn(p, ", ");
        if (!first)
            putchar(',');
        json_string(p, (size_t)(q - p));
    }
    p = pd->newkey;
    q = strstr(p, " (");
    printf("],\"fingerprint\":");
    json_string(p, 0 != q ? (size_t)(q - p) : (size_t)-1);
    printf(",\"type\":");
    if (0 != q)
        json_string(q + 2, strcspn(q + 2, ")"));
    else
        json_string("", 0);
    printf("}");
}

/* HOST, HOST:PORT or [HOST]:PORT as written in known_hosts */
static void normalize_name(const char *arg, char *name, size_t size)
{
    const char *colon = strchr(arg, ':');

    if ('[' == arg[0] || 0 == colon || colon != strrchr(arg, ':'))
        snprintf(name, size, "%s", arg);
    else if (0 == strcmp(colon + 1, "22"))
        snprintf(name, size, "%.*s", (int)(colon - arg), arg);
    else
        snprintf(name, size, "[%.*s]:%s", (int)(colon - arg), arg, colon + 1);
    lowercase(name);
}

static int do_hostkey(int argc, char *argv[])
{
    static struct pending pd;
    struct passwd *pw;
    char sid[192], store[MAX_PATH], path[MAX_PATH + 400], name[320], fp[160], want[160] = "";
    char dir[1024], kh[1100], out[4096], answer[16];
    const char *cmd = 2 <= argc ? argv[1] : 0;
    struct dirent *e;
    DIR *d;
    FILE *file;
    int i, res, found = 0;

    if (0 == cmd)
        usage();
    if (0 != strcmp(cmd, "list") && 0 != strcmp(cmd, "accept") && 0 != strcmp(cmd, "reject"))
        usage();
    pw = getpwuid(getuid());
    if (0 == pw || 0 != sid_of(pw, sid, sizeof sid))
    {
        fprintf(stderr, "sshfs-win: cannot determine the current Windows user\n");
        return 1;
    }
    res = open_store(sid, 0, store, sizeof store);
    if (0 > res)
    {
        fprintf(stderr, "sshfs-win: the host key folder is not safe to use; ask an administrator\n");
        return RC_HOSTKEY_STORE;
    }

    if (0 == strcmp(cmd, "list"))
    {
        int json = 3 == argc && 0 == strcmp(argv[2], "--json");
        if (2 != argc && !json)
            usage();
        if (json)
            printf("{\"version\":1,\"requests\":[");
        if (0 == res && 0 != (d = opendir(store)))
        {
            while (0 != (e = readdir(d)))
            {
                if (0 != strncmp(e->d_name, PENDING_PREFIX, sizeof PENDING_PREFIX - 1))
                    continue;
                snprintf(path, sizeof path, "%s/%s", store, e->d_name);
                if (0 != pending_load(path, &pd))
                    continue;
                if (json)
                {
                    if (0 != found++)
                        putchar(',');
                    json_pending(&pd);
                    continue;
                }
                if (0 == found++)
                    printf("Host key changes waiting for a decision:\n");
                printf("\n  %s\n    mount: %s\n    since: %s\n    known: %s\n    new:   %s\n",
                    pd.name, pd.prefix, pd.time, pd.known, pd.newkey);
            }
            closedir(d);
        }
        if (json)
            printf("]}\n");
        else if (0 == found)
            printf("No host key changes are waiting for a decision.\n");
        else
            printf("\nAccept a new key only if you know why it changed:\n"
                "  sshfs-win hostkey accept HOST[:PORT]\n"
                "  sshfs-win hostkey reject HOST[:PORT]\n");
        return 0;
    }

    if (3 > argc)
        usage();
    normalize_name(argv[2], name, sizeof name);
    for (i = 3; i < argc; i++)
        if (0 == strcmp(argv[i], "--fingerprint") && i + 1 < argc)
            snprintf(want, sizeof want, "%s", argv[++i]);
        else
            usage();

    found = 0;
    if (0 == res && 0 != (d = opendir(store)))
    {
        while (!found && 0 != (e = readdir(d)))
        {
            if (0 != strncmp(e->d_name, PENDING_PREFIX, sizeof PENDING_PREFIX - 1))
                continue;
            snprintf(path, sizeof path, "%s/%s", store, e->d_name);
            if (0 == pending_load(path, &pd) && 0 == strcasecmp(pd.name, name))
                found = 1;
        }
        closedir(d);
    }
    if (!found)
    {
        fprintf(stderr, "sshfs-win: no host key change of %s is waiting for a decision "
            "(see: sshfs-win hostkey list)\n", name);
        return 1;
    }

    if (0 == strcmp(cmd, "reject"))
    {
        if (0 != unlink(path))
        {
            fprintf(stderr, "sshfs-win: cannot remove %s: %s\n", path, strerror(errno));
            return 1;
        }
        printf("Rejected the new host key of %s. Mounts stay refused while the server shows this key.\n",
            pd.name);
        return 0;
    }

    if (0 != key_fingerprint(path, fp, sizeof fp))
    {
        fprintf(stderr, "sshfs-win: cannot read the new host key of %s\n", pd.name);
        return 1;
    }
    if ('\0' != want[0])
    {
        const char *a = 0 == strncmp(want, "SHA256:", 7) ? want + 7 : want;
        if (0 != strcmp(a, fp + 7))
        {
            fprintf(stderr, "sshfs-win: the new host key of %s is %s, not %s; nothing changed\n",
                pd.name, fp, want);
            return 1;
        }
    }
    else if (isatty(0))
    {
        printf("The host key of %s has changed.\n"
            "  mount: %s\n  since: %s\n  known: %s\n  new:   %s\n"
            "Accept the new key only if you know why it changed (for example, the server was reinstalled).\n"
            "Accept the new key of %s? [y/N] ",
            pd.name, pd.prefix, pd.time, pd.known, fp, pd.name);
        fflush(stdout);
        if (0 == fgets(answer, sizeof answer, stdin) ||
            ('y' != answer[0] && 'Y' != answer[0] && 'j' != answer[0] && 'J' != answer[0]))
        {
            printf("Nothing changed.\n");
            return 1;
        }
    }
    else
    {
        fprintf(stderr, "sshfs-win: not a terminal; to accept without a question, add "
            "--fingerprint with the fingerprint that you checked\n");
        return 2;
    }

    /* the user's own known_hosts: drop the old keys of NAME, add the new one */
    snprintf(dir, sizeof dir, "%s/.ssh", pw->pw_dir);
    if (0 != mkdir(dir, 0700) && EEXIST != errno)
    {
        fprintf(stderr, "sshfs-win: cannot create %s: %s\n", dir, strerror(errno));
        return 1;
    }
    snprintf(kh, sizeof kh, "%s/known_hosts", dir);
    if (0 == access(kh, F_OK))
    {
        /* rewrite the file only if it holds old keys of NAME (ssh-keygen keeps known_hosts.old) */
        char *fargv[] = { ssh_keygen, "-F", pd.name, "-f", kh, 0 };
        char *rargv[] = { ssh_keygen, "-R", pd.name, "-f", kh, 0 };
        if (0 == run_capture(fargv, out, sizeof out, 15) && 0 != strstr(out, "found"))
            run_capture(rargv, out, sizeof out, 15);
    }
    file = fopen(kh, "a+");
    if (0 == file)
    {
        fprintf(stderr, "sshfs-win: cannot write %s: %s\n", kh, strerror(errno));
        return 1;
    }
    if (0 == fseek(file, -1, SEEK_END) && '\n' != fgetc(file))
        fputc('\n', file);
    fseek(file, 0, SEEK_END);
    fprintf(file, "%s\n", pd.keyline);
    if (0 != fclose(file))
    {
        fprintf(stderr, "sshfs-win: cannot write %s: %s\n", kh, strerror(errno));
        return 1;
    }
    if (0 != unlink(path))
        fprintf(stderr, "sshfs-win: warning: cannot remove the request %s: %s\n", path, strerror(errno));
    if (0 != cygwin_conv_path(CCP_POSIX_TO_WIN_A | CCP_ABSOLUTE, kh, path, sizeof path))
        snprintf(path, sizeof path, "%.600s", kh);
    printf("Accepted the new host key of %s (%s); it is now in %s. Mount the drive again.\n",
        pd.name, fp, path);
    return 0;
}

static int do_cmd(int argc, char *argv[])
{
    if (200 < argc)
        usage();

    char *sshfs_argv[256] =
    {
        sshfs, 0,
    };

    concat_argv(sshfs_argv, argv + 1);

    fixenv_and_execv(sshfs, sshfs_argv);
    return 1;
}

static int do_svc(int argc, char *argv[])
{
#define SSHFS_ARGS                      \
    "-f",                               \
    "-orellinks",                       \
    "-ofstypename=SSHFS",               \
    "-o ssh_command=/usr/bin/ssh.exe",  \
    "-oServerAliveInterval=15",         \
    "-oServerAliveCountMax=3",          \
    "-oConnectTimeout=10",              \
    "-oreconnect"

    if (3 > argc || 200 < argc)
        usage();

    struct passwd *passwd = 0;
    char idmap[64], authmeth[64 + 1024], knownhosts[4096];
    char volpfx[256], portopt[256], remote[256], dest[256];
    char escaped[1024], escaped2[1024], sid[192], store[MAX_PATH], user_kh[1024];
    char who[256], who2[256];
    char *cls, *locuser, *locuser_nodom, *caller, *caller_nodom;
    char *userhost, *port, *root, *path, *p;
    int optind = 3, legacy, has_sid, res, i;

    snprintf(volpfx, sizeof volpfx, "--VolumePrefix=%s", argv[1]);

    /* translate backslash to forward slash */
    for (p = argv[1]; *p; p++)
        if ('\\' == *p)
            *p = '/';

    /* skip class name */
    p = argv[1];
    while ('/' == *p)
        p++;
    cls = p;
    while (*p && '/' != *p)
        p++;
    if (*p)
        *p++ = '\0';
    while ('/' == *p)
        p++;
    root = 1 == reg_get(cls, "sshfs.rootdir") ? "/" : "";

    /* parse instance name (syntax: [locuser=]user@host[!port]) */
    locuser = locuser_nodom = 0;
    userhost = p;
    port = 0;
    while (*p && '/' != *p)
    {
        if ('=' == *p)
        {
            *p = '\0';
            locuser = userhost;
            userhost = p + 1;
        }
        else if ('!' == *p)
        {
            *p = '\0';
            port = p + 1;
        }
        p++;
    }
    if (*p)
        *p++ = '\0';
    path = p;

    /*
     * The instance name comes from the UNC path, which any local user can choose.
     * Never let it be interpreted as a command line option by sshfs or ssh.
     */
    if ('\0' == userhost[0] || '-' == userhost[0])
    {
        fprintf(stderr, "sshfs-win: invalid user@host \"%s\"\n", userhost);
        exit(2);
    }
    if (port != 0)
    {
        if ('\0' == port[0] || strspn(port, "0123456789") != strlen(port))
        {
            fprintf(stderr, "sshfs-win: invalid port \"%s\"\n", port);
            exit(2);
        }
    }

    if (port != 0)
    {
        opt_escape(port, escaped, sizeof escaped);
        snprintf(portopt, sizeof portopt, "-oPort=%s", escaped);
    }
    else
    {
        portopt[0] = '\0';
    }
    snprintf(remote, sizeof remote, "%s:%s%s", userhost, root, path);
    snprintf(dest, sizeof dest, "%s", userhost);

    /* get local user name */
    if (4 <= argc && '-' != argv[3][0])
    {
        /*
         * The launcher passes the identity of the user requesting the mount (%U).
         * The file system runs as LocalSystem and reads the local user's private key,
         * so the [LOCUSER=] part of the UNC path must not name anybody else.
         * An argument that starts with '-' is an SSHFS option, not a user.
         */
        caller = argv[3];
        caller_nodom = 0;
        optind = 4;
        /* the Cygwin runtime does not remove double quotes around args with non-ASCII chars */
        if (caller[0] == '"')
        {
            size_t len = strlen(caller);
            if (len >= 2 && caller[len - 1] == '"')
            {
                caller[len - 1] = '\0';     /* remove the trailing quote... */
                ++caller;                   /* ...and the heading one       */
            }
        }
        /* translate backslash to '+' */
        for (p = caller; *p; p++)
            if ('\\' == *p)
            {
                *p = '+';
                caller_nodom = p + 1;
            }

        if (0 != locuser &&
            0 != strcasecmp(locuser, caller) &&
            (0 == caller_nodom || 0 != strcasecmp(locuser, caller_nodom)))
        {
            event_log("WARNING", RC_LOCUSER_REFUSED,
                "The drive %s (%s) was not mounted: the local user %s in the path is not the requesting user %s.",
                argv[2], volpfx + sizeof "--VolumePrefix=" - 1,
                win_user(locuser, who, sizeof who), win_user(caller, who2, sizeof who2));
            exit(RC_LOCUSER_REFUSED);
        }

        locuser = caller;
        locuser_nodom = caller_nodom;
    }
    else if (0 != locuser && 18 == geteuid())
    {
        /* as LocalSystem without the requesting user, [LOCUSER=] cannot be checked */
        event_log("WARNING", RC_LOCUSER_REFUSED,
            "The drive %s (%s) was not mounted: the local user %s in the path cannot be checked "
            "because the requesting user is missing.",
            argv[2], volpfx + sizeof "--VolumePrefix=" - 1, win_user(locuser, who, sizeof who));
        exit(RC_LOCUSER_REFUSED);
    }
    else if (0 == locuser)
    {
        p = userhost;
        while (*p && '@' != *p)
            p++;
        if (*p)
        {
            *p = '\0';
            locuser = userhost;
        }
    }

    snprintf(idmap, sizeof idmap, "-ouid=-1,gid=-1");
    if (0 != locuser)
    {
        /* get uid/gid from local user name */
        passwd = getpwnam(locuser);
        if (0 == passwd && 0 != locuser_nodom)
            passwd = getpwnam(locuser_nodom);
        if (0 != passwd)
            snprintf(idmap, sizeof idmap, "-ouid=%d,gid=%d", passwd->pw_uid, passwd->pw_gid);
    }

    /*
     * Host keys (NEO, see check_host_key): remembered on the first connection, a changed
     * key refuses the mount until the user accepts it. An explicit StrictHostKeyChecking=no
     * among the extra options keeps the behaviour of SSHFS-Win, which accepted any key.
     */
    legacy = 0;
    for (i = optind; i < argc; i++)
        if (contains_nocase(argv[i], "StrictHostKeyChecking=no") ||
            contains_nocase(argv[i], "StrictHostKeyChecking=off"))
            legacy = 1;
    if (legacy)
        snprintf(knownhosts, sizeof knownhosts, "-oUserKnownHostsFile=/dev/null");
    else
    {
        has_sid = 0 != passwd && 0 == sid_of(passwd, sid, sizeof sid);
        if (0 != open_store(has_sid ? sid : 0, 1, store, sizeof store))
        {
            event_log("ERROR", RC_HOSTKEY_STORE,
                "The drive %s (%s) was not mounted: the host key folder SSHFS-Win\\hostkeys in ProgramData "
                "is missing or not safe to use (it must be a real folder that belongs to SYSTEM or Administrators). "
                "Repair or reinstall NEO SSHFS-Win.",
                argv[2], volpfx + sizeof "--VolumePrefix=" - 1);
            exit(RC_HOSTKEY_STORE);
        }
        if (has_sid)
            snprintf(user_kh, sizeof user_kh, "%s/.ssh/known_hosts", passwd->pw_dir);
        res = check_host_key(dest, port, store, has_sid ? user_kh : 0,
            volpfx + sizeof "--VolumePrefix=" - 1, argv[2], locuser);
        if (0 != res)
            exit(res);

        opt_escape(store, escaped, sizeof escaped);
        if (has_sid)
        {
            opt_escape(user_kh, escaped2, sizeof escaped2);
            snprintf(knownhosts, sizeof knownhosts,
                "-oStrictHostKeyChecking=accept-new,CheckHostIP=no,UpdateHostKeys=no,"
                "UserKnownHostsFile=\"%s/known_hosts\" \"%s\"", escaped, escaped2);
        }
        else
            snprintf(knownhosts, sizeof knownhosts,
                "-oStrictHostKeyChecking=accept-new,CheckHostIP=no,UpdateHostKeys=no,"
                "UserKnownHostsFile=\"%s/known_hosts\"", escaped);
    }

    if (1 == reg_get(cls, "Credentials"))
        snprintf(authmeth, sizeof authmeth,
            "-opassword_stdin,password_stdout");
    else if (0 != passwd)
    {
        opt_escape(passwd->pw_dir, escaped, sizeof escaped);
        snprintf(authmeth, sizeof authmeth,
            "-oPreferredAuthentications=publickey,IdentityFile=\"%s/.ssh/id_rsa\"", escaped);
    }
    else
        snprintf(authmeth, sizeof authmeth,
            "-oPreferredAuthentications=publickey");

    char *sshfs_argv[256] =
    {
        sshfs, SSHFS_ARGS, idmap, authmeth, knownhosts, volpfx, portopt, remote, argv[2], 0,
    };

    if ('\0' == portopt[0])
    {
        /* if not passing a port option, remove it from sshfs_argv */
        int portopt_idx = 0;
        while (sshfs_argv[portopt_idx] != portopt)
            portopt_idx++;
        while (sshfs_argv[portopt_idx] != 0)
        {
            sshfs_argv[portopt_idx] = sshfs_argv[portopt_idx + 1];
            portopt_idx++;
        }
    }

    if (optind < argc)
        concat_argv(sshfs_argv, argv + optind);

    fixenv_and_execv(sshfs, sshfs_argv);
    return 1;

#undef SSHFS_ARGS
}

int main(int argc, char *argv[])
{
    const char *mode = argv[1];

    if (0 != mode && 0 == strcmp("cmd", mode))
        return do_cmd(argc - 1, argv + 1);
    if (0 != mode && 0 == strcmp("svc", mode))
        return do_svc(argc - 1, argv + 1);
    if (0 != mode && 0 == strcmp("hostkey", mode))
        return do_hostkey(argc - 1, argv + 1);

    usage();
    return 1;
}
