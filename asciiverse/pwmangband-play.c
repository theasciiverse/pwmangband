/*
 * asciiverse/pwmangband-play.c: the Windows edition of
 * asciiverse/pwmangband-play, built as pwmangband-play.exe (what av starts).
 *
 * With no arguments: a game on this machine. Starts a PWMAngband server,
 * connects the client to it in this console, and stops the server again
 * (Ctrl-Break, which it answers by saving the world and every character)
 * when the client quits. Everything is kept in %APPDATA%\pwmangband, the
 * folder both programs use, so the next game carries on where this one
 * stopped.
 * With arguments: just the client.
 *   pwmangband-play <host> [port]   join a server elsewhere (port 18346)
 *   pwmangband-play --list          pick a server from the metaserver list
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char dir[MAX_PATH], data[MAX_PATH], cfg[MAX_PATH];
static char runfile[MAX_PATH], slog[MAX_PATH];

static void die(const char *msg, const char *arg)
{
    fprintf(stderr, "pwmangband: ");
    fprintf(stderr, msg, arg);
    fprintf(stderr, "\n");
    exit(1);
}

/* Runs the client in this console with the given arguments, returns its
 * exit code */
static int run_client(const char *args)
{
    char cmd[4096];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    DWORD code = 1;

    snprintf(cmd, sizeof(cmd), "\"%s\\pwmangclient.exe\"%s%s", dir,
        args[0] ? " " : "", args);
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
        die("cannot start %s\\pwmangclient.exe", dir);
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return (int)code;
}

/* Copies mangband.cfg from src to dst line by line. With fresh set, makes
 * the changes for a private game (no report to the metaserver, no remote
 * console, listening on this machine only); with port set, the TCP port. */
static int rewrite_cfg(const char *src, const char *dst, int fresh, int port)
{
    FILE *in = fopen(src, "rb"), *out;
    char line[1024], tmp[MAX_PATH + 8];

    if (!in) return 0;
    snprintf(tmp, sizeof(tmp), "%s.new", dst);
    out = fopen(tmp, "wb");
    if (!out) { fclose(in); return 0; }
    while (fgets(line, sizeof(line), in))
    {
        const char *eol = strchr(line, '\r') ? "\r\n" : "\n";

        if (fresh && !strncmp(line, "REPORT_TO_METASERVER = ", 23))
            fprintf(out, "REPORT_TO_METASERVER = false%s", eol);
        else if (fresh && !strncmp(line, "CONSOLE_PASSWORD = ", 19))
            fprintf(out, "# CONSOLE_PASSWORD = (none: the console is off)%s", eol);
        else if (fresh && !strncmp(line, "CONSOLE_LOCAL_ONLY = ", 21))
            fprintf(out, "CONSOLE_LOCAL_ONLY = true%s", eol);
        else if (fresh && !strncmp(line, "BIND_NAME = ", 12))
            fprintf(out, "BIND_NAME = \"localhost\"%s", eol);
        else if (port && !strncmp(line, "TCP_PORT = ", 11))
            fprintf(out, "TCP_PORT = %d%s", port, eol);
        else
            fputs(line, out);
    }
    fclose(in);
    if (fclose(out) != 0) return 0;
    return MoveFileExA(tmp, dst, MOVEFILE_REPLACE_EXISTING) != 0;
}

/* Whether the server log has the given text in it */
static int log_has(const char *text)
{
    FILE *f = fopen(slog, "rb");
    char line[2048];
    int found = 0;

    if (!f) return 0;
    while (!found && fgets(line, sizeof(line), f))
        found = strstr(line, text) != NULL;
    fclose(f);
    return found;
}

static int alive(HANDLE h)
{
    return WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
}

/* The launcher keeps running through Ctrl-C and Ctrl-Break, so that it
 * still stops the server when the client is done; a closed console reaches
 * the server itself, which saves. */
static BOOL WINAPI on_ctrl(DWORD type)
{
    return type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT;
}

int main(int argc, char **argv)
{
    char *slash, args[4096] = "", cmd[MAX_PATH + 32], src[MAX_PATH + 16];
    const char *appdata = getenv("APPDATA"), *local = getenv("LOCALAPPDATA");
    PROCESS_INFORMATION srv;
    STARTUPINFOA si;
    SECURITY_ATTRIBUTES sa;
    HANDLE logh;
    FILE *f;
    int i, port, code;

    /* av install: the programs, mangband.cfg and lib\ sit beside this one */
    if (!GetModuleFileNameA(NULL, dir, sizeof(dir))) die("%s", "no program path");
    slash = strrchr(dir, '\\');
    if (slash) *slash = '\0';

    if (argc > 1)
    {
        if (!strcmp(argv[1], "--list")) return run_client("");
        for (i = 1; i < argc; i++)
        {
            strncat(args, i > 1 ? " \"" : "\"", sizeof(args) - strlen(args) - 1);
            strncat(args, argv[i], sizeof(args) - strlen(args) - 1);
            strncat(args, "\"", sizeof(args) - strlen(args) - 1);
        }
        return run_client(args);
    }

    /* The player's data folder, the same one the programs use */
    if (!appdata) die("%s", "APPDATA is not set");
    snprintf(data, sizeof(data), "%s\\pwmangband", appdata);
    CreateDirectoryA(data, NULL);
    snprintf(cfg, sizeof(cfg), "%s\\mangband.cfg", data);
    snprintf(runfile, sizeof(runfile), "%s\\server.run", data);
    if (local)
    {
        snprintf(slog, sizeof(slog), "%s\\asciiverse", local);
        CreateDirectoryA(slog, NULL);
        snprintf(slog, sizeof(slog), "%s\\asciiverse\\pwmangband-server.log", local);
    }
    else
        snprintf(slog, sizeof(slog), "%s\\pwmangband-server.log", data);

    /* The first game copies upstream's settings, changed for a private game;
     * the player may edit them afterwards */
    if (GetFileAttributesA(cfg) == INVALID_FILE_ATTRIBUTES)
    {
        snprintf(src, sizeof(src), "%s\\mangband.cfg", dir);
        if (!rewrite_cfg(src, cfg, 1, 0)) die("cannot write %s", cfg);
    }

    /* A local game already running for this player (another console): join
     * its world rather than start a second server on the same files */
    f = fopen(runfile, "r");
    if (f)
    {
        unsigned long opid = 0;
        int oport = 0;
        HANDLE h;

        if (fscanf(f, "%lu %d", &opid, &oport) == 2 && oport > 0
            && (h = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)opid)) != NULL)
        {
            int up = alive(h);

            CloseHandle(h);
            if (up)
            {
                fclose(f);
                snprintf(args, sizeof(args), "127.0.0.1 %d", oport);
                return run_client(args);
            }
        }
        fclose(f);
    }

    SetConsoleCtrlHandler(on_ctrl, TRUE);

    /* 18346 is PWMAngband's own port (it must be even); take the next one if
     * it is in use. A server whose port is taken keeps retrying the bind,
     * which shows in its log as "Create TCP socket..." with nothing after. */
    memset(&srv, 0, sizeof(srv));
    for (port = 18346; ; port += 2)
    {
        int bind = 0;

        if (port > 18366) die("%s", "no free port between 18346 and 18366");
        if (!rewrite_cfg(cfg, cfg, 0, port)) die("cannot write %s", cfg);

        sa.nLength = sizeof(sa);
        sa.lpSecurityDescriptor = NULL;
        sa.bInheritHandle = TRUE;
        logh = CreateFileA(slog, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
            &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (logh == INVALID_HANDLE_VALUE) die("cannot write %s", slog);

        /* The server shares this console, in a process group of its own so
         * that Ctrl-Break reaches it alone; its output goes to the log */
        memset(&si, 0, sizeof(si));
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = NULL;
        si.hStdOutput = logh;
        si.hStdError = logh;
        snprintf(cmd, sizeof(cmd), "\"%s\\pwmangband.exe\"", dir);
        if (!CreateProcessA(NULL, cmd, NULL, NULL, TRUE, CREATE_NEW_PROCESS_GROUP,
            NULL, data, &si, &srv))
            die("cannot start %s\\pwmangband.exe", dir);
        CloseHandle(logh);
        CloseHandle(srv.hThread);

        /* World generation takes a moment; wait until the server listens */
        for (i = 0; i < 120 && bind < 6 && alive(srv.hProcess); i++)
        {
            if (log_has("Server is running")) break;
            if (log_has("Create TCP socket")) bind++;
            Sleep(500);
        }
        if (log_has("Server is running") && alive(srv.hProcess)) break;
        TerminateProcess(srv.hProcess, 1);
        CloseHandle(srv.hProcess);
        if (bind < 6) die("the server did not start, see %s", slog);
    }

    f = fopen(runfile, "w");
    if (f)
    {
        fprintf(f, "%lu %d\n", (unsigned long)srv.dwProcessId, port);
        fclose(f);
    }

    snprintf(args, sizeof(args), "127.0.0.1 %d", port);
    code = run_client(args);

    /* Stop the server: Ctrl-Break makes it save everything and quit */
    GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, srv.dwProcessId);
    if (WaitForSingleObject(srv.hProcess, 60000) != WAIT_OBJECT_0)
        TerminateProcess(srv.hProcess, 1);
    CloseHandle(srv.hProcess);
    DeleteFileA(runfile);
    return code;
}
