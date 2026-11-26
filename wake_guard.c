#define _UNICODE
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <winhttp.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")

static WCHAR g_ini_path[MAX_PATH];
static WCHAR g_server[256] = L"ntfy.sh";
static WCHAR g_topic[256] = L"";
static int   g_interval_sec = 15;

static BOOL file_exists(const WCHAR *path) {
    DWORD attr = GetFileAttributesW(path);
    return (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY));
}

static void init_paths(void) {
    GetModuleFileNameW(NULL, g_ini_path, MAX_PATH);
    WCHAR *slash = wcsrchr(g_ini_path, L'\\');
    if (slash) {
        wcscpy(slash + 1, L"wake_guard.ini");
    } else {
        wcscpy(g_ini_path, L"wake_guard.ini");
    }
}

static void load_config(void) {
    GetPrivateProfileStringW(L"config", L"server", L"ntfy.sh", g_server, 256, g_ini_path);
    GetPrivateProfileStringW(L"config", L"topic", L"", g_topic, 256, g_ini_path);
    g_interval_sec = GetPrivateProfileIntW(L"config", L"interval", 15, g_ini_path);
    if (g_interval_sec < 5) g_interval_sec = 5;
}

static BOOL find_uu_remote(WCHAR *out_path, DWORD out_len) {
    const WCHAR *candidates[] = {
        L"C:\\Program Files (x86)\\Netease\\UURemote\\UURemote.exe",
        L"C:\\Program Files\\Netease\\UURemote\\UURemote.exe",
        L"D:\\Program Files (x86)\\Netease\\UURemote\\UURemote.exe",
        L"D:\\Program Files\\Netease\\UURemote\\UURemote.exe"
    };
    for (int i = 0; i < 4; i++) {
        if (file_exists(candidates[i])) {
            wcsncpy(out_path, candidates[i], out_len - 1);
            out_path[out_len - 1] = L'\0';
            return TRUE;
        }
    }

    WCHAR local_app[MAX_PATH];
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", local_app, MAX_PATH) > 0) {
        WCHAR buf[MAX_PATH];
        _snwprintf(buf, MAX_PATH, L"%s\\Netease\\UURemote\\UURemote.exe", local_app);
        if (file_exists(buf)) {
            wcsncpy(out_path, buf, out_len - 1);
            out_path[out_len - 1] = L'\0';
            return TRUE;
        }
    }

    const WCHAR *reg_roots[] = {
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall",
        L"SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall"
    };
    for (int r = 0; r < 2; r++) {
        HKEY hUninstall = NULL;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, reg_roots[r], 0, KEY_READ, &hUninstall) != ERROR_SUCCESS)
            continue;

        WCHAR subkey[256];
        DWORD idx = 0, sublen = 256;
        while (RegEnumKeyExW(hUninstall, idx++, subkey, &sublen, NULL, NULL, NULL, NULL) == ERROR_SUCCESS) {
            HKEY hApp = NULL;
            if (RegOpenKeyExW(hUninstall, subkey, 0, KEY_READ, &hApp) == ERROR_SUCCESS) {
                WCHAR name[256] = {0};
                DWORD nsize = sizeof(name);
                if (RegQueryValueExW(hApp, L"DisplayName", NULL, NULL, (LPBYTE)name, &nsize) == ERROR_SUCCESS) {
                    if (wcsstr(name, L"UU") != NULL && (wcsstr(name, L"远程") != NULL || wcsstr(name, L"Remote") != NULL)) {
                        WCHAR icon[MAX_PATH] = {0};
                        DWORD isize = sizeof(icon);
                        if (RegQueryValueExW(hApp, L"DisplayIcon", NULL, NULL, (LPBYTE)icon, &isize) == ERROR_SUCCESS) {
                            WCHAR *comma = wcschr(icon, L',');
                            if (comma) *comma = L'\0';
                            WCHAR *p = icon;
                            if (p[0] == L'\"') p++;
                            size_t len = wcslen(p);
                            if (len > 0 && p[len - 1] == L'\"') p[len - 1] = L'\0';
                            if (file_exists(p)) {
                                wcsncpy(out_path, p, out_len - 1);
                                out_path[out_len - 1] = L'\0';
                                RegCloseKey(hApp);
                                RegCloseKey(hUninstall);
                                return TRUE;
                            }
                        }
                    }
                }
                RegCloseKey(hApp);
            }
            sublen = 256;
        }
        RegCloseKey(hUninstall);
    }

    return FALSE;
}

static void trim_ascii(char *s) {
    char *p = s;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n')) {
        s[--len] = '\0';
    }
}

static void launch_preset_app(const char *cmd_utf8) {
    char clean[256];
    strncpy(clean, cmd_utf8, sizeof(clean) - 1);
    clean[sizeof(clean) - 1] = '\0';
    trim_ascii(clean);
    if (clean[0] == '\0') return;

    WCHAR key[256];
    MultiByteToWideChar(CP_UTF8, 0, clean, -1, key, 256);

    WCHAR exe_path[MAX_PATH] = {0};
    GetPrivateProfileStringW(L"apps", key, L"", exe_path, MAX_PATH, g_ini_path);

    if (exe_path[0] == L'\0' && _wcsicmp(key, L"uu") == 0) {
        find_uu_remote(exe_path, MAX_PATH);
    }

    if (exe_path[0] != L'\0' && file_exists(exe_path)) {
        ShellExecuteW(NULL, L"open", exe_path, NULL, NULL, SW_SHOWNORMAL);
    }
}

static BOOL extract_json_str(const char *json, const char *key, char *out, size_t out_len) {
    char pattern[64];
    _snprintf(pattern, sizeof(pattern), "\"%s\":\"", key);
    const char *p = strstr(json, pattern);
    if (!p) return FALSE;
    p += strlen(pattern);
    size_t i = 0;
    while (*p && *p != '\"' && i < out_len - 1) {
        if (*p == '\\' && *(p + 1)) {
            p++;
        }
        out[i++] = *p++;
    }
    out[i] = '\0';
    return TRUE;
}

static BOOL http_get(const WCHAR *server, const WCHAR *path, char *out_buf, size_t out_cap) {
    BOOL ok = FALSE;
    HINTERNET hSession = WinHttpOpen(L"UUGuard/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return FALSE;

    WinHttpSetTimeouts(hSession, 5000, 5000, 5000, 10000);
    HINTERNET hConnect = WinHttpConnect(hSession, server, INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (hConnect) {
        HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", path, NULL,
                                                WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                WINHTTP_FLAG_SECURE);
        if (hRequest) {
            if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                   WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(hRequest, NULL)) {
                size_t total = 0;
                DWORD avail = 0;
                while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
                    if (total + avail >= out_cap) {
                        avail = (DWORD)(out_cap - 1 - total);
                    }
                    if (avail == 0) break;
                    DWORD read_bytes = 0;
                    if (WinHttpReadData(hRequest, out_buf + total, avail, &read_bytes)) {
                        total += read_bytes;
                    } else {
                        break;
                    }
                }
                out_buf[total] = '\0';
                ok = TRUE;
            }
            WinHttpCloseHandle(hRequest);
        }
        WinHttpCloseHandle(hConnect);
    }
    WinHttpCloseHandle(hSession);
    return ok;
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, PWSTR pCmdLine, int nCmdShow) {
    (void)hInstance; (void)hPrevInstance; (void)pCmdLine; (void)nCmdShow;

    HANDLE hMutex = CreateMutexW(NULL, TRUE, L"Local\\UUGuardSingleInstanceMutex");
    if (hMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(hMutex);
        return 0;
    }

    init_paths();
    load_config();

    if (g_topic[0] == L'\0' || wcsstr(g_topic, L"请改成") != NULL) {
        if (hMutex) CloseHandle(hMutex);
        return 0;
    }

    char last_id[64] = "";
    char *resp = (char *)malloc(65536);
    if (!resp) {
        if (hMutex) CloseHandle(hMutex);
        return 1;
    }

    WCHAR init_url[512];
    _snwprintf(init_url, 512, L"/%s/json?poll=1&since=latest", g_topic);
    if (http_get(g_server, init_url, resp, 65536)) {
        char id_buf[64];
        if (extract_json_str(resp, "id", id_buf, sizeof(id_buf))) {
            strncpy(last_id, id_buf, sizeof(last_id) - 1);
        }
    }

    for (;;) {
        Sleep((DWORD)g_interval_sec * 1000);

        WCHAR poll_url[512];
        if (last_id[0] != '\0') {
            WCHAR w_last_id[64];
            MultiByteToWideChar(CP_UTF8, 0, last_id, -1, w_last_id, 64);
            _snwprintf(poll_url, 512, L"/%s/json?poll=1&since=%s", g_topic, w_last_id);
        } else {
            _snwprintf(poll_url, 512, L"/%s/json?poll=1&since=latest", g_topic);
        }

        if (http_get(g_server, poll_url, resp, 65536)) {
            char *line = strtok(resp, "\n");
            while (line) {
                char id_buf[64] = {0};
                char msg_buf[512] = {0};
                if (extract_json_str(line, "id", id_buf, sizeof(id_buf))) {
                    strncpy(last_id, id_buf, sizeof(last_id) - 1);
                }
                if (extract_json_str(line, "message", msg_buf, sizeof(msg_buf))) {
                    launch_preset_app(msg_buf);
                }
                line = strtok(NULL, "\n");
            }
        }
    }

    free(resp);
    if (hMutex) CloseHandle(hMutex);
    return 0;
}