/*
 * KioskProject bootstrapper.
 *
 * Pulls the Continuum app payload from github.com/vuesae/kiosk (main branch),
 * unpacks it into %LOCALAPPDATA%\KioskProject and starts the app with the
 * bundled pythonw.exe. Compiled as a console program so download progress is
 * visible; the console closes once the app is launched.
 *
 * Repo layout it expects:
 *   version.txt            current payload version
 *   manifest.txt           lines of "<path> <bytes>" listing the zip parts
 *   parts/payload.zip.001  the parts are appended in order into one zip
 */
#define UNICODE
#define _UNICODE
#define _WIN32_WINNT 0x0600
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "miniz.h"

#ifdef LOCAL_TEST
static const wchar_t *REPO_HOST = L"127.0.0.1";
static const wchar_t *REPO_PATH = L"/vuesae/kiosk/main/";
#define REPO_PORT 8080
#define REPO_FLAGS 0
#else
static const wchar_t *REPO_HOST = L"raw.githubusercontent.com";
static const wchar_t *REPO_PATH = L"/vuesae/kiosk/main/";
#define REPO_PORT INTERNET_DEFAULT_HTTPS_PORT
#define REPO_FLAGS WINHTTP_FLAG_SECURE
#endif

#define MAX_PARTS 64

typedef struct {
    wchar_t rel[160];
    char relA[160];
    unsigned long long size;
} Part;

static wchar_t g_base[MAX_PATH * 2];   /* %LOCALAPPDATA%\KioskProject */

/* ------------------------------------------------------------------ paths */

static void make_dirs(const wchar_t *path)
{
    wchar_t tmp[MAX_PATH * 2];
    wcsncpy(tmp, path, MAX_PATH * 2 - 1);
    tmp[MAX_PATH * 2 - 1] = 0;
    for (wchar_t *p = tmp + 1; *p; p++) {
        if (*p == L'\\' || *p == L'/') {
            wchar_t s = *p;
            *p = 0;
            CreateDirectoryW(tmp, NULL);
            *p = s;
        }
    }
    CreateDirectoryW(tmp, NULL);
}

static void make_parent_dirs(const wchar_t *file)
{
    wchar_t tmp[MAX_PATH * 2];
    wcsncpy(tmp, file, MAX_PATH * 2 - 1);
    tmp[MAX_PATH * 2 - 1] = 0;
    wchar_t *s = wcsrchr(tmp, L'\\');
    if (s) {
        *s = 0;
        make_dirs(tmp);
    }
}

/* ------------------------------------------------------------------ http */

static HINTERNET g_sess;
static HINTERNET g_conn;

static int http_open(const wchar_t *rel, HINTERNET *pReq)
{
    wchar_t path[MAX_PATH * 2];
    /* Unique query string bypasses stale CDN/proxy caches for version.txt,
       manifest.txt and the payload parts (raw.githubusercontent.com caches
       branch URLs for several minutes after a push). */
    swprintf(path, MAX_PATH * 2, L"%ls%ls?cb=%llu", REPO_PATH, rel,
             (unsigned long long)GetTickCount64());

    HINTERNET hReq = WinHttpOpenRequest(g_conn, L"GET", path, NULL,
                                        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                        REPO_FLAGS);
    if (!hReq) return -1;
    DWORD pol = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(hReq, WINHTTP_OPTION_REDIRECT_POLICY, &pol, sizeof(pol));
    WinHttpAddRequestHeaders(hReq, L"Cache-Control: no-cache\r\nPragma: no-cache\r\n",
                             (DWORD)-1L, WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    if (!WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(hReq, NULL)) {
        WinHttpCloseHandle(hReq);
        return -2;
    }
    DWORD status = 0, len = sizeof(status);
    if (!WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &len, WINHTTP_NO_HEADER_INDEX)) {
        WinHttpCloseHandle(hReq);
        return -3;
    }
    *pReq = hReq;
    return (int)status;
}

static int http_get_text(const wchar_t *rel, char *out, int cap)
{
    HINTERNET hReq = NULL;
    int st = http_open(rel, &hReq);
    if (st != 200) {
        if (hReq) WinHttpCloseHandle(hReq);
        return st <= 0 ? st : -st;
    }
    int n = 0;
    DWORD avail = 0;
    for (;;) {
        if (!WinHttpQueryDataAvailable(hReq, &avail)) break;
        if (avail == 0) break;
        char buf[1024];
        DWORD got = 0;
        DWORD want = avail > sizeof(buf) ? (DWORD)sizeof(buf) : avail;
        if (!WinHttpReadData(hReq, buf, want, &got) || got == 0) break;
        for (DWORD i = 0; i < got && n + 1 < cap; i++) out[n++] = buf[i];
    }
    out[n] = 0;
    WinHttpCloseHandle(hReq);
    while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r' || out[n - 1] == ' ' || out[n - 1] == '\t'))
        out[--n] = 0;
    return n > 0 ? 200 : -4;
}

/* stream a repo file straight onto the end of an open handle */
static int http_append_file(const wchar_t *rel, HANDLE h, unsigned long long *pSize)
{
    HINTERNET hReq = NULL;
    int st = http_open(rel, &hReq);
    if (st != 200) {
        if (hReq) WinHttpCloseHandle(hReq);
        return st <= 0 ? st : -st;
    }
    unsigned long long done = 0;
    int ok = 1;
    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(hReq, &avail)) { ok = 0; break; }
        if (avail == 0) break;
        char buf[65536];
        DWORD got = 0;
        DWORD want = avail > sizeof(buf) ? (DWORD)sizeof(buf) : avail;
        if (!WinHttpReadData(hReq, buf, want, &got) || got == 0) { ok = 0; break; }
        DWORD wrote = 0;
        if (!WriteFile(h, buf, got, &wrote, NULL) || wrote != got) { ok = 0; break; }
        done += got;
    }
    WinHttpCloseHandle(hReq);
    if (!ok) return -11;
    if (pSize) *pSize = done;
    return 200;
}

/* ------------------------------------------------------------------ local */

static int read_local_text(const wchar_t *path, char *out, int cap)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD got = 0;
    ReadFile(h, out, (DWORD)(cap - 1), &got, NULL);
    CloseHandle(h);
    out[got] = 0;
    while (got > 0 && (out[got - 1] == '\n' || out[got - 1] == '\r' || out[got - 1] == ' ' || out[got - 1] == '\t'))
        out[--got] = 0;
    return got > 0;
}

static int write_local_text(const wchar_t *path, const char *text)
{
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD wrote = 0;
    WriteFile(h, text, (DWORD)strlen(text), &wrote, NULL);
    CloseHandle(h);
    return wrote == strlen(text);
}

/* ------------------------------------------------------------- manifest */

static int parse_manifest(const char *text, Part *parts, int maxParts)
{
    int n = 0;
    const char *p = text;
    while (*p && n < maxParts) {
        while (*p == '\n' || *p == '\r' || *p == ' ' || *p == '\t') p++;
        if (!*p) break;
        const char *s = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
        size_t len = (size_t)(p - s);
        if (len > 0 && len < sizeof(parts[0].relA)) {
            memcpy(parts[n].relA, s, len);
            parts[n].relA[len] = 0;
            for (size_t i = 0; i <= len; i++)
                parts[n].rel[i] = (wchar_t)(unsigned char)parts[n].relA[i];
            while (*p == ' ' || *p == '\t') p++;
            parts[n].size = strtoull(p, (char **)&p, 10);
            n++;
        }
        while (*p && *p != '\n') p++;
    }
    return n;
}

/* ----------------------------------------------------------------- unpack */

static size_t write_cb(void *pOpaque, mz_uint64 ofs, const void *pBuf, size_t n)
{
    (void)ofs;
    HANDLE h = *(HANDLE *)pOpaque;
    DWORD wrote = 0;
    if (!WriteFile(h, pBuf, (DWORD)n, &wrote, NULL)) return 0;
    return (size_t)wrote;
}

static int unpack(const unsigned char *buf, uint64_t psize, const wchar_t *base)
{
    mz_zip_archive zip;
    memset(&zip, 0, sizeof(zip));
    if (!mz_zip_reader_init_mem(&zip, buf, (size_t)psize, 0)) return -1;

    mz_uint nf = mz_zip_reader_get_num_files(&zip);
    int err = 0;
    for (mz_uint i = 0; i < nf; i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&zip, i, &st)) { err = 2; break; }

        wchar_t wrel[MAX_PATH * 2];
        int wn = MultiByteToWideChar(CP_UTF8, 0, st.m_filename, -1, wrel, MAX_PATH * 2);
        if (wn <= 0) { err = 3; break; }
        for (wchar_t *p = wrel; *p; p++)
            if (*p == L'/') *p = L'\\';

        wchar_t dst[MAX_PATH * 2];
        swprintf(dst, MAX_PATH * 2, L"%ls\\%ls", base, wrel);

        if (st.m_is_directory) {
            make_dirs(dst);
            continue;
        }
        make_parent_dirs(dst);
        HANDLE h = CreateFileW(dst, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE) { err = 4; break; }
        if (!mz_zip_reader_extract_to_callback(&zip, i, write_cb, &h, 0)) {
            CloseHandle(h);
            err = 5;
            break;
        }
        CloseHandle(h);
    }
    mz_zip_reader_end(&zip);
    return err;
}

static unsigned long long fnv1a(const char *s)
{
    unsigned long long h = 1469598103934665603ULL;
    while (s && *s) {
        h ^= (unsigned char)*s++;
        h *= 1099511628211ULL;
    }
    return h;
}

static void fmt_size(char *buf, size_t cap, unsigned long long bytes)
{
    if (bytes >= 1024ULL * 1024ULL)
        snprintf(buf, cap, "%.1f MB", (double)bytes / (1024.0 * 1024.0));
    else if (bytes >= 1024ULL)
        snprintf(buf, cap, "%.0f kB", (double)bytes / 1024.0);
    else
        snprintf(buf, cap, "%llu B", bytes);
}

int main(void)
{
    SetConsoleOutputCP(CP_UTF8);
    printf("kiosk  -  github.com/vuesae/kiosk\n\n");

    wchar_t lad[MAX_PATH] = { 0 };
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", lad, MAX_PATH) || !lad[0]) {
        wchar_t up[MAX_PATH] = { 0 };
        GetEnvironmentVariableW(L"USERPROFILE", up, MAX_PATH);
        swprintf(lad, MAX_PATH, L"%ls\\AppData\\Local", up);
    }
    swprintf(g_base, MAX_PATH * 2, L"%ls\\KioskProject", lad);
    make_dirs(g_base);

    g_sess = WinHttpOpen(L"kiosk-bootstrap/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                         WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!g_sess) {
        printf("cannot reach the network\n");
        printf("press Enter to close\n");
        (void)getchar();
        return 1;
    }
    HINTERNET hConn = WinHttpConnect(g_sess, REPO_HOST, REPO_PORT, 0);
    if (!hConn) {
        printf("cannot reach %ls\n", REPO_HOST);
        printf("press Enter to close\n");
        (void)getchar();
        return 1;
    }
    g_conn = hConn;

    wchar_t pyw[MAX_PATH * 2], app[MAX_PATH * 2], stampPath[MAX_PATH * 2];
    swprintf(pyw, MAX_PATH * 2, L"%ls\\python\\pythonw.exe", g_base);
    swprintf(app, MAX_PATH * 2, L"%ls\\app\\app.py", g_base);
    swprintf(stampPath, MAX_PATH * 2, L"%ls\\.stamp", g_base);
    int haveLocal = (GetFileAttributesW(pyw) != INVALID_FILE_ATTRIBUTES &&
                     GetFileAttributesW(app) != INVALID_FILE_ATTRIBUTES);

    char ver[64] = { 0 };
    int vst = http_get_text(L"version.txt", ver, (int)sizeof(ver));
    char cur[160] = { 0 };
    int hasStamp = read_local_text(stampPath, cur, (int)sizeof(cur));

    /* Stamp = remote version + hash of manifest.txt. This makes an interrupted
       or stale-CDN update self-heal and also forces a refresh when an older
       bootstrapper stamped only the version string. */
    char *mtext = NULL;
    char stampWant[128] = { 0 };
    if (vst == 200) {
        mtext = (char *)malloc(4096);
        if (mtext) {
            int mst = http_get_text(L"manifest.txt", mtext, 4096);
            if (mst == 200) {
                snprintf(stampWant, sizeof(stampWant), "%s#%016llx", ver, fnv1a(mtext));
            } else {
                free(mtext);
                mtext = NULL;
            }
        }
    }

    int upToDate = (vst == 200 && stampWant[0] && hasStamp && haveLocal &&
                    strcmp(stampWant, cur) == 0);
    int launch = 0;

    if (upToDate) {
        printf("version %s  (up to date)\n", ver);
        launch = 1;
    } else if (vst != 200 && haveLocal) {
        printf("offline  -  starting the copy already here\n");
        launch = 1;
    } else if (vst != 200) {
        printf("could not reach the repository (http %d)\n", vst);
        printf("check the connection, or push the files to github.com/vuesae/kiosk\n\n");
        printf("press Enter to close\n");
        (void)getchar();
        return 1;
    } else {
        printf("version %s  (local %s)\n", ver, hasStamp ? cur : "-");

        if (!mtext) mtext = (char *)malloc(4096);
        if (!mtext) return 1;
        int mst = (stampWant[0] != 0) ? 200 : http_get_text(L"manifest.txt", mtext, 4096);
        if (mst != 200) {
            free(mtext);
            printf("could not read the file list (http %d)\n", mst);
            if (haveLocal) {
                printf("starting the copy already here\n");
                launch = 1;
            } else {
                printf("press Enter to close\n");
                (void)getchar();
                return 1;
            }
        } else {
            Part parts[MAX_PARTS];
            int np = parse_manifest(mtext, parts, MAX_PARTS);
            free(mtext);
            mtext = NULL;
            if (np <= 0) {
                printf("the file list on the server is empty\n\n");
                printf("press Enter to close\n");
                (void)getchar();
                return 1;
            }
            printf("pulling %d part(s) from github.com/vuesae/kiosk\n\n", np);

            wchar_t dlDir[MAX_PATH * 2], zipPath[MAX_PATH * 2];
            swprintf(dlDir, MAX_PATH * 2, L"%ls\\.dl", g_base);
            swprintf(zipPath, MAX_PATH * 2, L"%ls\\payload.zip", dlDir);
            make_dirs(dlDir);
            HANDLE hZip = CreateFileW(zipPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                                      FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
            int failed = 0;
            unsigned long long total = 0;
            if (hZip == INVALID_HANDLE_VALUE) {
                printf("cannot write into %ls\n\n", g_base);
                printf("press Enter to close\n");
                (void)getchar();
                return 1;
            }
            for (int i = 0; i < np; i++) {
                unsigned long long sz = 0;
                int r = http_append_file(parts[i].rel, hZip, &sz);
                char szbuf[32];
                fmt_size(szbuf, sizeof(szbuf), sz);
                if (r == 200 && (parts[i].size == 0 || sz == parts[i].size)) {
                    printf("  %-30ls %10s\n", parts[i].rel, szbuf);
                    total += sz;
                } else {
                    printf("  %-30ls  failed (%d)\n", parts[i].rel, r);
                    failed = 1;
                    break;
                }
            }
            FlushFileBuffers(hZip);
            CloseHandle(hZip);
            if (failed || total == 0) {
                DeleteFileW(zipPath);
                RemoveDirectoryW(dlDir);
                printf("\ndownload did not finish  -  will try again next start\n");
                if (haveLocal) {
                    printf("starting the copy already here\n");
                    launch = 1;
                } else {
                    printf("press Enter to close\n");
                    (void)getchar();
                    return 1;
                }
            } else {
                printf("\nunpacking\n\n");
                HANDLE hIn = CreateFileW(zipPath, GENERIC_READ, FILE_SHARE_READ, NULL,
                                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
                if (hIn == INVALID_HANDLE_VALUE) {
                    printf("could not reopen the payload\n\n");
                    printf("press Enter to close\n");
                    (void)getchar();
                    return 1;
                }
                unsigned char *buf = (unsigned char *)malloc((size_t)total);
                if (!buf) {
                    CloseHandle(hIn);
                    printf("not enough memory for the payload\n\n");
                    printf("press Enter to close\n");
                    (void)getchar();
                    return 1;
                }
                unsigned long long done = 0;
                while (done < total) {
                    DWORD r = 0;
                    DWORD want = (DWORD)((total - done) > 0x1000000ULL ? 0x1000000ULL : (total - done));
                    if (!ReadFile(hIn, buf + done, want, &r, NULL) || r == 0) break;
                    done += r;
                }
                CloseHandle(hIn);
                if (done != total) {
                    free(buf);
                    DeleteFileW(zipPath);
                    printf("payload is incomplete  -  will try again next start\n\n");
                    printf("press Enter to close\n");
                    (void)getchar();
                    return 1;
                }
                HANDLE mx = CreateMutexW(NULL, FALSE, L"Local\\KioskProjectStartup");
                if (mx) WaitForSingleObject(mx, 180000);
                int e = unpack(buf, total, g_base);
                free(buf);
                if (e == 0) {
                    write_local_text(stampPath, stampWant[0] ? stampWant : ver);
                } else if (e == 4 || e == 5) {
                    printf("\nSome files are in use. Close Continuum completely, then run KioskProject.exe again.\n\n");
                }
                if (mx) { ReleaseMutex(mx); CloseHandle(mx); }
                DeleteFileW(zipPath);
                RemoveDirectoryW(dlDir);
                if (e != 0) {
                    printf("could not unpack the app (code %d)\n\n", e);
                    printf("press Enter to close\n");
                    (void)getchar();
                    return 1;
                }
                printf("ready\n");
                launch = 1;
            }
        }
    }

    if (!launch) return 1;

    haveLocal = (GetFileAttributesW(pyw) != INVALID_FILE_ATTRIBUTES &&
                 GetFileAttributesW(app) != INVALID_FILE_ATTRIBUTES);
    if (!haveLocal) {
        printf("app files are missing  -  cannot start\n\n");
        printf("press Enter to close\n");
        (void)getchar();
        return 1;
    }

    printf("starting\n");
    fflush(stdout);

    wchar_t cmd[MAX_PATH * 4];
    swprintf(cmd, MAX_PATH * 4, L"\"%ls\" \"%ls\"", pyw, app);
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    /* pythonw is a GUI process: do not hand it the console pipes */
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = si.hStdOutput = si.hStdError = NULL;
    ZeroMemory(&pi, sizeof(pi));
    if (!CreateProcessW(pyw, cmd, NULL, NULL, FALSE, 0, NULL, g_base, &si, &pi)) {
        printf("could not start the app (error %lu)\n", GetLastError());
        printf("press Enter to close\n");
        (void)getchar();
        return 1;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    WinHttpCloseHandle(hConn);
    WinHttpCloseHandle(g_sess);
    return 0;
}
