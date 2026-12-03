#define _UNICODE
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <winhttp.h>
#include <shellapi.h>
#include <shlobj.h>
#include <commdlg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wchar.h>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "ole32.lib")

#define IDC_TOPIC_EDIT    101
#define IDC_GEN_TOPIC     102
#define IDC_APPS_EDIT     103
#define IDC_ADD_APP       104
#define IDC_STARTUP_CHK   105
#define IDC_SAVE_START    106
#define IDC_GEN_HTML      107

static WCHAR g_exe_path[MAX_PATH];
static WCHAR g_ini_path[MAX_PATH];
static WCHAR g_html_path[MAX_PATH];
static WCHAR g_server[256] = L"ntfy.sh";
static WCHAR g_topic[256] = L"";
static int   g_interval_sec = 15;

static HWND g_hTopic, g_hApps, g_hStartup;

static BOOL file_exists(const WCHAR *path) {
    DWORD attr = GetFileAttributesW(path);
    return (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY));
}

static void init_paths(void) {
    GetModuleFileNameW(NULL, g_exe_path, MAX_PATH);
    wcscpy(g_ini_path, g_exe_path);
    WCHAR *slash = wcsrchr(g_ini_path, L'\\');
    if (slash) wcscpy(slash + 1, L"wake_guard.ini");
    else wcscpy(g_ini_path, L"wake_guard.ini");

    wcscpy(g_html_path, g_exe_path);
    slash = wcsrchr(g_html_path, L'\\');
    if (slash) wcscpy(slash + 1, L"wake.html");
    else wcscpy(g_html_path, L"wake.html");
}

static void gen_random_topic(WCHAR *out, size_t len) {
    const WCHAR *chars = L"abcdefghijklmnopqrstuvwxyz0123456789";
    srand((unsigned int)(time(NULL) ^ GetTickCount()));
    wcscpy(out, L"wg-");
    for (int i = 3; i < 15 && (size_t)i < len - 1; i++) {
        out[i] = chars[rand() % 36];
    }
    out[15] = L'\0';
}

static void load_config(void) {
    GetPrivateProfileStringW(L"config", L"server", L"ntfy.sh", g_server, 256, g_ini_path);
    GetPrivateProfileStringW(L"config", L"topic", L"", g_topic, 256, g_ini_path);
    g_interval_sec = GetPrivateProfileIntW(L"config", L"interval", 15, g_ini_path);
    if (g_interval_sec < 5) g_interval_sec = 5;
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
        if (*p == '\\' && *(p + 1)) p++;
        out[i++] = *p++;
    }
    out[i] = '\0';
    return TRUE;
}

static BOOL http_get(const WCHAR *server, const WCHAR *path, char *out_buf, size_t out_cap) {
    BOOL ok = FALSE;
    HINTERNET hSession = WinHttpOpen(L"WakeGuard/1.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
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
                    if (total + avail >= out_cap) avail = (DWORD)(out_cap - 1 - total);
                    if (avail == 0) break;
                    DWORD read_bytes = 0;
                    if (WinHttpReadData(hRequest, out_buf + total, avail, &read_bytes)) total += read_bytes;
                    else break;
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

static int run_daemon(void) {
    HANDLE hMutex = CreateMutexW(NULL, TRUE, L"Local\\WakeGuardSingleInstanceMutex");
    if (hMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(hMutex);
        return 0;
    }

    load_config();
    if (g_topic[0] == L'\0') {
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

static void set_startup(BOOL enable) {
    WCHAR startup_dir[MAX_PATH];
    if (SHGetFolderPathW(NULL, CSIDL_STARTUP, NULL, 0, startup_dir) != S_OK) return;

    WCHAR lnk_path[MAX_PATH];
    _snwprintf(lnk_path, MAX_PATH, L"%s\\WakeGuard.lnk", startup_dir);

    if (!enable) {
        DeleteFileW(lnk_path);
        return;
    }

    CoInitialize(NULL);
    IShellLinkW *psl = NULL;
    if (SUCCEEDED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&psl))) {
        psl->lpVtbl->SetPath(psl, g_exe_path);
        psl->lpVtbl->SetArguments(psl, L"--daemon");
        IPersistFile *ppf = NULL;
        if (SUCCEEDED(psl->lpVtbl->QueryInterface(psl, &IID_IPersistFile, (void **)&ppf))) {
            ppf->lpVtbl->Save(ppf, lnk_path, TRUE);
            ppf->lpVtbl->Release(ppf);
        }
        psl->lpVtbl->Release(psl);
    }
    CoUninitialize();
}

static BOOL is_startup_enabled(void) {
    WCHAR startup_dir[MAX_PATH];
    if (SHGetFolderPathW(NULL, CSIDL_STARTUP, NULL, 0, startup_dir) != S_OK) return FALSE;
    WCHAR lnk_path[MAX_PATH];
    _snwprintf(lnk_path, MAX_PATH, L"%s\\WakeGuard.lnk", startup_dir);
    return file_exists(lnk_path);
}

/* Use URL encoding for topics and command data. The page inserts button labels
 * with textContent and never includes local executable paths. */
static BOOL write_url_component(FILE *f, const WCHAR *value) {
    char utf8[1024];
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value, -1,
                             utf8, sizeof(utf8), NULL, NULL)) return FALSE;
    for (const unsigned char *p = (const unsigned char *)utf8; *p; ++p) {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
            (*p >= '0' && *p <= '9') || *p == '-' || *p == '_' ||
            *p == '.' || *p == '~') {
            if (fputc(*p, f) == EOF) return FALSE;
        } else if (fprintf(f, "%%%02X", (unsigned)*p) < 0) {
            return FALSE;
        }
    }
    return TRUE;
}

/* The daemon also expects a host name, not a full URL, and uses HTTPS/443. */
static BOOL is_server_hostname(const WCHAR *server) {
    if (!*server) return FALSE;
    for (const WCHAR *p = server; *p; ++p) {
        if (!((*p >= L'a' && *p <= L'z') || (*p >= L'A' && *p <= L'Z') ||
              (*p >= L'0' && *p <= L'9') || *p == L'.' || *p == L'-')) return FALSE;
    }
    return TRUE;
}

static BOOL generate_wake_html(const WCHAR *path, const WCHAR *server,
                               const WCHAR *topic, WCHAR *apps) {
    if (!is_server_hostname(server)) return FALSE;
    FILE *f = _wfopen(path, L"wb");
    if (!f) return FALSE;
    fputs(
        "<!DOCTYPE html><html lang=\"zh-CN\"><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>WakeGuard 远程唤醒</title>"
        "<style>body{font-family:sans-serif;max-width:420px;margin:40px auto;padding:0 16px;text-align:center}"
        "button{width:100%;padding:16px;font-size:18px;margin:10px 0;border:0;border-radius:10px;background:#2563eb;color:#fff;cursor:pointer}"
        "#msg{margin-top:16px;min-height:1.5em}</style></head><body>"
        "<h2>远程唤醒</h2><main id=\"apps\" data-url=\"https://", f);
    /* Server is limited to hostname characters, and the topic is a single URL segment. */
    for (const WCHAR *p = server; *p; ++p) fputc((char)*p, f);
    fputc('/', f);
    BOOL ok = write_url_component(f, topic);
    fputs("\">", f);

    BOOL has_apps = FALSE;
    for (WCHAR *entry = apps; ok && *entry; entry += wcslen(entry) + 1) {
        WCHAR *sep = wcschr(entry, L'=');
        if (!sep || !sep[1]) continue;
        *sep = L'\0';
        fputs("<button type=\"button\" data-command=\"", f);
        ok = write_url_component(f, entry);
        fputs("\"></button>", f);
        *sep = L'=';
        has_apps = TRUE;
    }
    if (!has_apps) fputs("<p>没有配置可启动的程序。</p>", f);

    fputs(
        "</main><div id=\"msg\" role=\"status\"></div>"
        "<script>const apps=document.getElementById('apps'),msg=document.getElementById('msg');"
        "for(const button of apps.querySelectorAll('button')){"
        "const cmd=decodeURIComponent(button.dataset.command);"
        "button.textContent='启动 '+cmd;"
        "button.addEventListener('click',async()=>{"
        "button.disabled=true;msg.textContent='发送中...';"
        "try{const r=await fetch(apps.dataset.url,{method:'POST',body:cmd});"
        "msg.textContent=r.ok?'已发送: '+cmd:'发送失败';}"
        "catch{msg.textContent='网络错误';}finally{button.disabled=false;}"
        "});}</script></body></html>", f);
    if (ferror(f)) ok = FALSE;
    if (fclose(f) != 0) ok = FALSE;
    return ok;
}

static BOOL ini_space(WCHAR ch) {
    return ch == L' ' || ch == L'\t';
}

/* Convert editable lines to the double-NUL-terminated Win32 INI section format. */
static BOOL build_apps_section(WCHAR *lines, WCHAR *section) {
    WCHAR *dst = section;
    for (WCHAR *line = lines; *line;) {
        WCHAR *end = line + wcscspn(line, L"\r\n");
        WCHAR *next = end + wcsspn(end, L"\r\n");
        while (line < end && ini_space(*line)) ++line;
        if (line < end && *line != L';') {
            WCHAR *eq = line;
            while (eq < end && *eq != L'=') ++eq;
            if (eq == end || *line == L'[') return FALSE;
            WCHAR *key_end = eq;
            while (key_end > line && ini_space(key_end[-1])) --key_end;
            if (key_end == line) return FALSE;
            int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, line,
                                            (int)(key_end - line), NULL, 0, NULL, NULL);
            if (bytes <= 0 || bytes > 255) return FALSE;

            /* Windows INI key lookup is case-insensitive. Reject ambiguous entries. */
            for (const WCHAR *p = section; p < dst; p += wcslen(p) + 1) {
                int len = (int)(wcschr(p, L'=') - p);
                if (CompareStringOrdinal(line, (int)(key_end - line), p, len, TRUE)
                        == CSTR_EQUAL) return FALSE;
            }
            while (line < key_end) *dst++ = *line++;
            *dst++ = L'=';
            WCHAR *value = eq + 1;
            while (value < end && ini_space(*value)) ++value;
            while (end > value && ini_space(end[-1])) --end;
            while (value < end) *dst++ = *value++;
            *dst++ = L'\0';
        }
        line = next;
    }
    *dst++ = L'\0';
    if (dst == section + 1) *dst = L'\0';
    return TRUE;
}

static BOOL make_temp_path(WCHAR *path) {
    WCHAR dir[MAX_PATH];
    wcscpy(dir, g_ini_path);
    WCHAR *slash = wcsrchr(dir, L'\\');
    if (!slash) return FALSE;
    slash[1] = L'\0';
    return GetTempFileNameW(dir, L"wgc", 0, path) != 0;
}

static BOOL save_config(const WCHAR *topic, WCHAR *lines, const WCHAR **error) {
    WCHAR section[8193] = {0};
    WCHAR ini_tmp[MAX_PATH] = {0}, html_tmp[MAX_PATH] = {0};
    WCHAR server[256];
    *error = L"无法写入配置或生成 wake.html。请检查程序目录是否可写。";

    if (!topic[0] || wcspbrk(topic, L" \t\r\n")) {
        *error = L"Topic 不能为空，也不能包含空白字符。";
        goto fail;
    }
    if (!build_apps_section(lines, section)) {
        *error = L"请按“指令名=程序路径”填写白名单，指令名不能为空、过长或重复。";
        goto fail;
    }
    if (!make_temp_path(ini_tmp) || !make_temp_path(html_tmp)) goto fail;
    if (file_exists(g_ini_path)) {
        if (!CopyFileW(g_ini_path, ini_tmp, FALSE)) goto fail;
    } else {
        /* The Win32 Unicode profile API requires a UTF-16 BOM for new INIs. */
        FILE *f = _wfopen(ini_tmp, L"wb");
        if (!f) goto fail;
        static const WCHAR defaults[] = L"\xFEFF[config]\r\nserver=ntfy.sh\r\ninterval=15\r\n";
        size_t len = sizeof(defaults) / sizeof(defaults[0]) - 1;
        BOOL ok = fwrite(defaults, sizeof(WCHAR), len, f) == len;
        if (fclose(f) != 0 || !ok) goto fail;
    }
    GetPrivateProfileStringW(L"config", L"server", L"ntfy.sh", server, 256, ini_tmp);
    if (!is_server_hostname(server)) {
        *error = L"server 应填写 ntfy 的主机名，不含 https://、端口或路径。";
        goto fail;
    }
    if (!WritePrivateProfileStringW(L"config", L"topic", topic, ini_tmp) ||
        !WritePrivateProfileSectionW(L"apps", section, ini_tmp)) goto fail;
    WritePrivateProfileStringW(NULL, NULL, NULL, ini_tmp);

    /* Read the persisted list so HTML reflects exactly what the daemon can see. */
    WCHAR saved_apps[8193] = {0};
    DWORD n = GetPrivateProfileSectionW(L"apps", saved_apps, 8193, ini_tmp);
    if (n >= 8191 || !generate_wake_html(html_tmp, server, topic, saved_apps)) goto fail;

    if (!MoveFileExW(ini_tmp, g_ini_path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        goto fail;
    ini_tmp[0] = L'\0';
    WritePrivateProfileStringW(NULL, NULL, NULL, g_ini_path);
    if (!MoveFileExW(html_tmp, g_html_path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        *error = L"配置已保存，但无法替换 wake.html。请检查该文件是否可写。";
        goto fail;
    }
    return TRUE;

fail:
    if (ini_tmp[0]) DeleteFileW(ini_tmp);
    if (html_tmp[0]) DeleteFileW(html_tmp);
    return FALSE;
}

static BOOL save_ini_from_ui(HWND hwnd) {
    WCHAR topic[256] = {0};
    WCHAR lines[8192] = {0};
    const WCHAR *error;
    if (GetWindowTextLengthW(g_hTopic) >= 256 ||
        GetWindowTextLengthW(g_hApps) >= 8192) {
        error = L"Topic 或程序白名单过长，无法保存。";
    } else {
        GetWindowTextW(g_hTopic, topic, 256);
        GetWindowTextW(g_hApps, lines, 8192);
        if (save_config(topic, lines, &error)) {
            set_startup(SendMessageW(g_hStartup, BM_GETCHECK, 0, 0) == BST_CHECKED);
            return TRUE;
        }
    }
    MessageBoxW(hwnd, error, L"WakeGuard", MB_OK | MB_ICONERROR);
    return FALSE;
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        HFONT hFont = (HFONT)GetStockObject(DEFAULT_GUI_FONT);

        HWND hL1 = CreateWindowW(L"STATIC", L"Topic（远程唤醒口令）:", WS_CHILD | WS_VISIBLE,
                                 16, 16, 200, 20, hwnd, NULL, NULL, NULL);
        SendMessageW(hL1, WM_SETFONT, (WPARAM)hFont, TRUE);

        g_hTopic = CreateWindowW(L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                                 16, 38, 280, 24, hwnd, (HMENU)IDC_TOPIC_EDIT, NULL, NULL);
        SendMessageW(g_hTopic, WM_SETFONT, (WPARAM)hFont, TRUE);

        HWND hGen = CreateWindowW(L"BUTTON", L"随机生成", WS_CHILD | WS_VISIBLE,
                                  306, 37, 86, 26, hwnd, (HMENU)IDC_GEN_TOPIC, NULL, NULL);
        SendMessageW(hGen, WM_SETFONT, (WPARAM)hFont, TRUE);

        HWND hL2 = CreateWindowW(L"STATIC", L"预设程序白名单（格式：指令名=程序路径）:", WS_CHILD | WS_VISIBLE,
                                 16, 74, 300, 20, hwnd, NULL, NULL, NULL);
        SendMessageW(hL2, WM_SETFONT, (WPARAM)hFont, TRUE);

        g_hApps = CreateWindowW(L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL,
                                16, 96, 376, 120, hwnd, (HMENU)IDC_APPS_EDIT, NULL, NULL);
        SendMessageW(g_hApps, WM_SETFONT, (WPARAM)hFont, TRUE);

        HWND hAdd = CreateWindowW(L"BUTTON", L"浏览添加程序...", WS_CHILD | WS_VISIBLE,
                                  16, 224, 120, 26, hwnd, (HMENU)IDC_ADD_APP, NULL, NULL);
        SendMessageW(hAdd, WM_SETFONT, (WPARAM)hFont, TRUE);

        g_hStartup = CreateWindowW(L"BUTTON", L"开机自启（后台静默运行）", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                   150, 227, 240, 20, hwnd, (HMENU)IDC_STARTUP_CHK, NULL, NULL);
        SendMessageW(g_hStartup, WM_SETFONT, (WPARAM)hFont, TRUE);

        HWND hSave = CreateWindowW(L"BUTTON", L"保存并后台启动", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                                   16, 264, 180, 32, hwnd, (HMENU)IDC_SAVE_START, NULL, NULL);
        SendMessageW(hSave, WM_SETFONT, (WPARAM)hFont, TRUE);

        HWND hHtml = CreateWindowW(L"BUTTON", L"打开手机唤醒页(wake.html)", WS_CHILD | WS_VISIBLE,
                                   206, 264, 186, 32, hwnd, (HMENU)IDC_GEN_HTML, NULL, NULL);
        SendMessageW(hHtml, WM_SETFONT, (WPARAM)hFont, TRUE);

        load_config();
        if (g_topic[0] == L'\0') gen_random_topic(g_topic, 256);
        SetWindowTextW(g_hTopic, g_topic);

        WCHAR apps_init[8192] = L"";
        if (!file_exists(g_ini_path)) {
            wcscpy(apps_init, L"uu=C:\\Program Files\\Netease\\GameViewer\\GameViewer.exe");
        } else {
            WCHAR sec[8192] = {0};
            DWORD n = GetPrivateProfileSectionW(L"apps", sec, 8192, g_ini_path);
            size_t used = 0;
            for (const WCHAR *p = sec; *p; p += wcslen(p) + 1) {
                size_t len = wcslen(p);
                if (used + len + 3 > 8192) {
                    n = 8190;
                    break;
                }
                if (used) {
                    apps_init[used++] = L'\r';
                    apps_init[used++] = L'\n';
                }
                wcscpy(apps_init + used, p);
                used += len;
            }
            if (n >= 8190) {
                MessageBoxW(hwnd, L"程序白名单过长，请先编辑 wake_guard.ini。",
                            L"WakeGuard", MB_OK | MB_ICONERROR);
                return -1;
            }
        }
        SetWindowTextW(g_hApps, apps_init);
        SendMessageW(g_hStartup, BM_SETCHECK, is_startup_enabled() ? BST_CHECKED : BST_UNCHECKED, 0);
        break;
    }
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_GEN_TOPIC: {
            WCHAR t[64];
            gen_random_topic(t, 64);
            SetWindowTextW(g_hTopic, t);
            break;
        }
        case IDC_ADD_APP: {
            WCHAR file[MAX_PATH] = {0};
            OPENFILENAMEW ofn = {0};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = hwnd;
            ofn.lpstrFilter = L"可执行程序 (*.exe)\0*.exe\0所有文件 (*.*)\0*.*\0";
            ofn.lpstrFile = file;
            ofn.nMaxFile = MAX_PATH;
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
            if (GetOpenFileNameW(&ofn)) {
                WCHAR cur[8192] = {0};
                int len = GetWindowTextLengthW(g_hApps);
                if (len < 0 || (size_t)len + wcslen(file) + 16 >= 8192) {
                    MessageBoxW(hwnd, L"程序白名单过长。", L"WakeGuard", MB_OK | MB_ICONERROR);
                    break;
                }
                GetWindowTextW(g_hApps, cur, 8192);
                WCHAR base[16] = L"app";
                WCHAR section[8193] = {0};
                if (!build_apps_section(cur, section)) {
                    MessageBoxW(hwnd, L"请先修正现有白名单。", L"WakeGuard", MB_OK | MB_ICONERROR);
                    break;
                }
                for (unsigned i = 2; ; ++i) {
                    BOOL found = FALSE;
                    for (const WCHAR *p = section; *p; p += wcslen(p) + 1) {
                        int k = (int)(wcschr(p, L'=') - p);
                        if (CompareStringOrdinal(base, (int)wcslen(base), p, k, TRUE) == CSTR_EQUAL) {
                            found = TRUE;
                            break;
                        }
                    }
                    if (!found) break;
                    swprintf(base, sizeof(base) / sizeof(*base), L"app%u", i);
                }
                if (cur[0]) wcscat(cur, L"\r\n");
                wcscat(cur, base);
                wcscat(cur, L"=");
                wcscat(cur, file);
                SetWindowTextW(g_hApps, cur);
            }
            break;
        }
        case IDC_SAVE_START:
            if (!save_ini_from_ui(hwnd)) break;
            ShellExecuteW(NULL, L"open", g_exe_path, L"--daemon", NULL, SW_HIDE);
            MessageBoxW(hwnd, L"已保存配置、生成 wake.html，并在后台静默启动。", L"WakeGuard", MB_OK | MB_ICONINFORMATION);
            DestroyWindow(hwnd);
            break;
        case IDC_GEN_HTML:
            if (!save_ini_from_ui(hwnd)) break;
            ShellExecuteW(NULL, L"open", g_html_path, NULL, NULL, SW_SHOWNORMAL);
            break;
        }
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        break;
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    return 0;
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, PWSTR pCmdLine, int nCmdShow) {
    (void)hPrevInstance; (void)nCmdShow;
    init_paths();

    if (pCmdLine && wcsstr(pCmdLine, L"--daemon") != NULL) {
        return run_daemon();
    }

    WNDCLASSW wc = {0};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"WakeGuardConfigWnd";
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    RegisterClassW(&wc);

    HWND hwnd = CreateWindowW(L"WakeGuardConfigWnd", L"WakeGuard 配置",
                              WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                              CW_USEDEFAULT, CW_USEDEFAULT, 424, 345,
                              NULL, NULL, hInstance, NULL);
    if (!hwnd) return 1;
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
