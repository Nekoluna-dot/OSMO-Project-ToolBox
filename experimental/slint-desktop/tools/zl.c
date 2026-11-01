/* Linker wrapper: forwards rustc's link args to zig cc for aarch64-linux-gnu.
 * A native .exe avoids the Windows `cmd /c` quote-mangling that .bat wrappers
 * hit when paths contain spaces. rustc may pass args in an @response file
 * (LLVM escaping: `\\`->`\`, `\x`->`x`); we parse it, drop the GNU-ld flag
 * lld-on-zig rejects, and re-quote everything for CreateProcess. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *cmd;
static size_t len, cap;

static void ensure(size_t need) {
    while (len + need >= cap) { cap *= 2; cmd = (char *)realloc(cmd, cap); }
}

static void add_arg(const char *arg) {
    ensure(strlen(arg) * 2 + 4);
    cmd[len++] = '"';
    size_t bs = 0;
    for (const char *p = arg; *p; p++) {
        if (*p == '\\') { bs++; }
        else if (*p == '"') {
            for (size_t i = 0; i < bs * 2 + 1; i++) cmd[len++] = '\\';
            cmd[len++] = '"';
            bs = 0;
        } else {
            for (size_t i = 0; i < bs; i++) cmd[len++] = '\\';
            bs = 0;
            cmd[len++] = *p;
        }
    }
    for (size_t i = 0; i < bs * 2; i++) cmd[len++] = '\\';
    cmd[len++] = '"';
    cmd[len] = 0;
}

static void push(const char *arg) {
    if (strstr(arg, "--fix-cortex-a53-843419")) return;
    ensure(4);
    cmd[len++] = ' ';
    cmd[len] = 0;
    add_arg(arg);
}

static int read_file(const char *path, char **out) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = (char *)malloc(sz + 1);
    if (!buf) { fclose(f); return 0; }
    size_t n = fread(buf, 1, sz, f);
    buf[n] = 0;
    fclose(f);
    *out = buf;
    return 1;
}

int main(int argc, char **argv) {
    cap = 1 << 20;
    cmd = (char *)malloc(cap);
    const char *pre = "\"C:\\zig\\zig.exe\" cc -g -fno-sanitize=all -target aarch64-linux-gnu.2.35";
    strcpy(cmd, pre);
    len = strlen(cmd);

    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        if (arg[0] == '@') {
            char *buf = NULL;
            if (read_file(arg + 1, &buf)) {
                char *p = buf;
                while (*p) {
                    char *e = p;
                    while (*e && *e != '\n' && *e != '\r') e++;
                    /* unescape p..e */
                    char *tmp = (char *)malloc((size_t)(e - p) + 1);
                    size_t ti = 0;
                    for (char *q = p; q < e; q++) {
                        if (*q == '\\' && q + 1 < e) { q++; tmp[ti++] = *q; }
                        else tmp[ti++] = *q;
                    }
                    tmp[ti] = 0;
                    if (ti > 0) push(tmp);
                    free(tmp);
                    p = e;
                    while (*p == '\r' || *p == '\n') p++;
                }
                free(buf);
                continue;
            }
        }
        push(arg);
    }

    STARTUPINFOA si; ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si);
    PROCESS_INFORMATION pi; ZeroMemory(&pi, sizeof(pi));
    if (!CreateProcessA(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
        fprintf(stderr, "zl.exe: CreateProcess failed: %lu\n", GetLastError());
        return 1;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return (int)code;
}
