/*
 * WolTray 4.0 - крошечная программа в трее для включения устройств по Wake-on-LAN.
 *
 * Ничего не делает в фоне: окно просто ждёт сообщений (0% CPU).
 * Статус устройств проверяется ТОЛЬКО при наведении на иконку / клике.
 * Устройства берутся из devices.txt рядом с exe (UTF-8), по одному на строку:
 *     Название|MAC|IP|Порт|Выключение
 * Выключение: 1 = в меню есть пункт "Выключить" (shutdown /s /m \\IP), 0 или пусто = нет.
 * Порт - TCP-порт для проверки "включено/выключено" (по умолчанию 3389).
 * Порт 0 = проверять обычным ping (ICMP).
 *
 * Ключ:  WolTray.exe /stop   - закрыть уже запущенную копию.
 */
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define _WIN32_WINNT 0x0601
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#include <iphlpapi.h>
#include <icmpapi.h>

#define MAXDEV    3
#define WM_TRAY   (WM_APP + 1)
#define CLS       L"WolTrayHiddenWnd"
#define STALE_MS  4000
#define WM_JOB    (WM_APP + 2)

typedef struct {
    WCHAR name[48];
    BYTE  mac[6];
    IN_ADDR addr;
    int   port;
    int   canoff;
    volatile int online;
} DEV;

static DEV   g_dev[MAXDEV];
static int   g_n;
static DWORD g_last;
static int   g_have;
static HICON g_icon;
static HBITMAP g_bmOn, g_bmOff;
static HWND  g_wnd;
static UINT  g_tbc;

/* ---------- иконка: рисуем сами, внешних файлов не нужно ---------- */
static HICON MakeIcon(DWORD rgb)
{
    const int S = 32;
    BITMAPINFO bi;
    DWORD *px = NULL;
    HDC dc;
    HBITMAP color, mask;
    ICONINFO ii;
    HICON ic;
    int x, y, sx, sy;

    ZeroMemory(&bi, sizeof bi);
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = S;
    bi.bmiHeader.biHeight = -S;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    dc = GetDC(NULL);
    color = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void **)&px, NULL, 0);
    ReleaseDC(NULL, dc);
    mask = CreateBitmap(S, S, 1, 1, NULL);
    if (!color || !mask || !px) {
        if (color) DeleteObject(color);
        if (mask) DeleteObject(mask);
        return LoadIconW(NULL, IDI_APPLICATION);
    }

    for (y = 0; y < S; y++) {
        for (x = 0; x < S; x++) {
            int hit = 0;
            for (sy = 0; sy < 4; sy++) {
                for (sx = 0; sx < 4; sx++) {
                    float u = ((x + (sx + 0.5f) / 4.0f) / S) * 2.0f - 1.0f;
                    float v = ((y + (sy + 0.5f) / 4.0f) / S) * 2.0f - 1.0f;
                    float r2 = u * u + v * v;
                    int ring = (r2 >= 0.3364f && r2 <= 0.7744f) && !(u < 0.2f && u > -0.2f && v < 0.0f);
                    int bar  = (u <= 0.1f && u >= -0.1f && v >= -0.95f && v <= 0.05f);
                    if (ring || bar) hit++;
                }
            }
            {
                DWORD a = (DWORD)(hit * 255 / 16);
                DWORD r = ((rgb >> 16) & 0xFF) * a / 255, g = ((rgb >> 8) & 0xFF) * a / 255, b = (rgb & 0xFF) * a / 255;
                px[y * S + x] = (a << 24) | (r << 16) | (g << 8) | b;
            }
        }
    }

    ii.fIcon = TRUE;
    ii.xHotspot = 0;
    ii.yHotspot = 0;
    ii.hbmMask = mask;
    ii.hbmColor = color;
    ic = CreateIconIndirect(&ii);
    DeleteObject(color);
    DeleteObject(mask);
    return ic ? ic : LoadIconW(NULL, IDI_APPLICATION);
}

/* цвет иконки: белая на тёмной панели задач, тёмно-серая на светлой */
static DWORD IconColor(void)
{
    DWORD light = 0, sz = sizeof light;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"SystemUsesLightTheme", RRF_RT_REG_DWORD, NULL, &light, &sz);
    return light ? 0x202020 : 0xFFFFFF;
}

/* маленький цветной кружок для пунктов меню (рисуем сами, эмодзи не нужны) */
static HBITMAP Dot(DWORD rgb)
{
    BITMAPINFO bi;
    DWORD *px = NULL;
    HDC dc;
    HBITMAP bm;
    int x, y, sx, sy;

    ZeroMemory(&bi, sizeof bi);
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = 16;
    bi.bmiHeader.biHeight = -16;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    dc = GetDC(NULL);
    bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void **)&px, NULL, 0);
    ReleaseDC(NULL, dc);
    if (!bm || !px) return NULL;

    for (y = 0; y < 16; y++) {
        for (x = 0; x < 16; x++) {
            int hit = 0;
            for (sy = 0; sy < 4; sy++) {
                for (sx = 0; sx < 4; sx++) {
                    float dx = x + (sx + 0.5f) / 4.0f - 8.0f;
                    float dy = y + (sy + 0.5f) / 4.0f - 8.0f;
                    if (dx * dx + dy * dy <= 42.25f) hit++;
                }
            }
            {
                DWORD a = (DWORD)(hit * 255 / 16);
                DWORD r = ((rgb >> 16) & 0xFF) * a / 255, g = ((rgb >> 8) & 0xFF) * a / 255, b = (rgb & 0xFF) * a / 255;
                px[y * 16 + x] = (a << 24) | (r << 16) | (g << 8) | b;
            }
        }
    }
    return bm;
}

/* ---------- разбор devices.txt ---------- */
static int HexVal(WCHAR c)
{
    if (c >= L'0' && c <= L'9') return c - L'0';
    if (c >= L'a' && c <= L'f') return c - L'a' + 10;
    if (c >= L'A' && c <= L'F') return c - L'A' + 10;
    return -1;
}

static int ParseMac(const WCHAR *s, BYTE *out)
{
    int n = 0, hi = -1;
    for (; *s; s++) {
        int v = HexVal(*s);
        if (v < 0) {
            if (*s == L':' || *s == L'-' || *s == L' ') continue;
            return 0;
        }
        if (hi < 0) hi = v;
        else {
            if (n >= 6) return 0;
            out[n++] = (BYTE)(hi * 16 + v);
            hi = -1;
        }
    }
    return n == 6 && hi < 0;
}

static int ParseInt(const WCHAR *s, int def)
{
    int v = 0, any = 0;
    while (*s == L' ') s++;
    for (; *s >= L'0' && *s <= L'9'; s++) { v = v * 10 + (*s - L'0'); any = 1; if (v > 65535) return def; }
    return any ? v : def;
}

static void LoadDevices(void)
{
    WCHAR path[MAX_PATH];
    WCHAR *sl;
    HANDLE f;
    char buf[4096];
    static WCHAR w[4096];
    DWORD n = 0;
    int off, wl;
    WCHAR *p;

    g_n = 0;
    if (!GetModuleFileNameW(NULL, path, MAX_PATH)) return;
    sl = wcsrchr(path, L'\\');
    if (!sl) return;
    lstrcpyW(sl + 1, L"devices.txt");

    f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    if (!ReadFile(f, buf, sizeof buf - 1, &n, NULL)) n = 0;
    CloseHandle(f);
    if (!n) return;

    off = (n >= 3 && (BYTE)buf[0] == 0xEF && (BYTE)buf[1] == 0xBB && (BYTE)buf[2] == 0xBF) ? 3 : 0;
    wl = MultiByteToWideChar(CP_UTF8, 0, buf + off, (int)n - off, w, 4095);
    if (wl <= 0) return;
    w[wl] = 0;

    p = w;
    while (*p && g_n < MAXDEV) {
        WCHAR *line = p, *fld[5], *q;
        int L, k = 0;
        DEV *d;

        while (*p && *p != L'\n') p++;
        if (*p) *p++ = 0;
        L = lstrlenW(line);
        while (L && (line[L - 1] == L'\r' || line[L - 1] == L' ')) line[--L] = 0;
        if (!L || line[0] == L'#') continue;

        fld[0] = line; k = 1;
        for (q = line; *q && k < 5; q++) {
            if (*q == L'|') { *q = 0; fld[k++] = q + 1; }
        }
        if (k < 3) continue;

        d = &g_dev[g_n];
        ZeroMemory(d, sizeof *d);
        lstrcpynW(d->name, fld[0], 48);
        if (!ParseMac(fld[1], d->mac)) continue;
        if (InetPtonW(AF_INET, fld[2], &d->addr) != 1) continue;
        d->port = (k >= 4) ? ParseInt(fld[3], 3389) : 3389;
        d->canoff = (k >= 5 && ParseInt(fld[4], 0) == 1) ? 1 : 0;
        g_n++;
    }
}

/* ---------- проверка статуса ---------- */
static int TcpCheck(IN_ADDR a, int port)
{
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in sa;
    u_long nb = 1;
    int ok = 0;

    if (s == INVALID_SOCKET) return 0;
    ioctlsocket(s, FIONBIO, &nb);
    ZeroMemory(&sa, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons((u_short)port);
    sa.sin_addr = a;

    if (connect(s, (struct sockaddr *)&sa, sizeof sa) == 0) {
        ok = 1;
    } else if (WSAGetLastError() == WSAEWOULDBLOCK) {
        fd_set wr, ex;
        struct timeval tv;
        FD_ZERO(&wr); FD_ZERO(&ex);
        FD_SET(s, &wr); FD_SET(s, &ex);
        tv.tv_sec = 0; tv.tv_usec = 500000;
        if (select(0, NULL, &wr, &ex, &tv) > 0) {
            if (FD_ISSET(s, &wr)) ok = 1;
            else {
                int err = 0, len = sizeof err;
                getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&err, &len);
                /* порт закрыт, но хост ответил отказом = хост включён */
                if (err == WSAECONNREFUSED) ok = 1;
            }
        }
    }
    closesocket(s);
    return ok;
}

static int PingCheck(IN_ADDR a)
{
    HANDLE h = IcmpCreateFile();
    char data[4] = { 'p', 'i', 'n', 'g' };
    BYTE rep[sizeof(ICMP_ECHO_REPLY) + 64];
    DWORD r;
    int ok;

    if (h == INVALID_HANDLE_VALUE) return 0;
    r = IcmpSendEcho(h, a.S_un.S_addr, data, sizeof data, NULL, rep, sizeof rep, 500);
    ok = (r > 0 && ((PICMP_ECHO_REPLY)rep)->Status == IP_SUCCESS);
    IcmpCloseHandle(h);
    return ok;
}

static DWORD WINAPI Probe(LPVOID p)
{
    DEV *d = (DEV *)p;
    d->online = (d->port > 0) ? TcpCheck(d->addr, d->port) : PingCheck(d->addr);
    return 0;
}

/* ---------- трей ---------- */
static void NID(NOTIFYICONDATAW *n)
{
    ZeroMemory(n, sizeof *n);
    n->cbSize = sizeof *n;
    n->hWnd = g_wnd;
    n->uID = 1;
}

static void BuildTip(WCHAR *tip, int cap)
{
    int i;
    tip[0] = 0;
    if (!g_n) {
        lstrcpynW(tip, L"WolTray: нет устройств (см. WolTrayManager.exe)", cap);
        return;
    }
    for (i = 0; i < g_n; i++) {
        WCHAR nm[24], line[96];
        lstrcpynW(nm, g_dev[i].name, 24);
        wsprintfW(line, L"%s: %s", nm, g_dev[i].online ? L"включено" : L"выключено");
        if (lstrlenW(tip) + lstrlenW(line) + 2 >= cap) break;
        if (i) lstrcatW(tip, L"\n");
        lstrcatW(tip, line);
    }
}

static void UpdateTip(void)
{
    NOTIFYICONDATAW nd;
    NID(&nd);
    nd.uFlags = NIF_TIP;
    BuildTip(nd.szTip, 127);
    Shell_NotifyIconW(NIM_MODIFY, &nd);
}

static void AddIcon(void)
{
    NOTIFYICONDATAW nd;
    NID(&nd);
    nd.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nd.uCallbackMessage = WM_TRAY;
    nd.hIcon = g_icon;
    BuildTip(nd.szTip, 127);
    Shell_NotifyIconW(NIM_ADD, &nd);
}

static void Balloon(const WCHAR *text)
{
    NOTIFYICONDATAW nd;
    NID(&nd);
    nd.uFlags = NIF_INFO;
    nd.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;
    lstrcpynW(nd.szInfoTitle, L"WolTray", 64);
    lstrcpynW(nd.szInfo, text, 256);
    Shell_NotifyIconW(NIM_MODIFY, &nd);
}

static void ApplyIcon(void)
{
    NOTIFYICONDATAW nd;
    HICON old = g_icon;
    g_icon = MakeIcon(IconColor());
    NID(&nd);
    nd.uFlags = NIF_ICON;
    nd.hIcon = g_icon;
    Shell_NotifyIconW(NIM_MODIFY, &nd);
    if (old) DestroyIcon(old);
}

static void Refresh(void)
{
    HANDLE h[MAXDEV];
    int i;
    LoadDevices();
    if (g_n) {
        for (i = 0; i < g_n; i++) h[i] = CreateThread(NULL, 0, Probe, &g_dev[i], 0, NULL);
        WaitForMultipleObjects(g_n, h, TRUE, 1500);
        for (i = 0; i < g_n; i++) if (h[i]) CloseHandle(h[i]);
    }
    g_last = GetTickCount();
    g_have = 1;
    UpdateTip();
}

static void RefreshIfStale(void)
{
    if (!g_have || (DWORD)(GetTickCount() - g_last) > STALE_MS) Refresh();
}

/* ---------- Wake-on-LAN ---------- */
static int SendWol(const DEV *d)
{
    SOCKET s;
    BYTE pkt[102];
    BOOL on = TRUE;
    struct sockaddr_in to;
    int i, sent = 0;

    for (i = 0; i < 6; i++) pkt[i] = 0xFF;
    for (i = 0; i < 16; i++) CopyMemory(pkt + 6 + i * 6, d->mac, 6);

    s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return 0;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char *)&on, sizeof on);

    ZeroMemory(&to, sizeof to);
    to.sin_family = AF_INET;
    to.sin_port = htons(9);

    /* общий broadcast */
    to.sin_addr.s_addr = INADDR_BROADCAST;
    if (sendto(s, (const char *)pkt, sizeof pkt, 0, (struct sockaddr *)&to, sizeof to) > 0) sent++;

    /* broadcast своей подсети (x.x.x.255) - надёжнее при нескольких адаптерах */
    to.sin_addr = d->addr;
    ((BYTE *)&to.sin_addr)[3] = 255;
    if (sendto(s, (const char *)pkt, sizeof pkt, 0, (struct sockaddr *)&to, sizeof to) > 0) sent++;

    closesocket(s);
    return sent > 0;
}

/* ---------- удалённое выключение: shutdown /s /m \\IP (в отдельном потоке) ---------- */
typedef struct {
    WCHAR ip[20];
    WCHAR name[48];
    DWORD code;
} JOB;

static DWORD WINAPI ShutdownThread(LPVOID p)
{
    JOB *j = (JOB *)p;
    WCHAR sysdir[MAX_PATH], cmd[MAX_PATH + 160];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    DWORD code = 1;

    GetSystemDirectoryW(sysdir, MAX_PATH);
    wsprintfW(cmd, L"\"%s\\shutdown.exe\" /s /m \\\\%s /t 0 /c \"Выключение из WolTray\"", sysdir, j->ip);
    ZeroMemory(&si, sizeof si);
    si.cb = sizeof si;
    if (CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        if (WaitForSingleObject(pi.hProcess, 60000) == WAIT_OBJECT_0) {
            GetExitCodeProcess(pi.hProcess, &code);
        } else {
            TerminateProcess(pi.hProcess, 1);
            code = ERROR_TIMEOUT;
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    } else {
        code = GetLastError();
    }
    j->code = code;
    if (!PostMessageW(g_wnd, WM_JOB, 0, (LPARAM)j)) HeapFree(GetProcessHeap(), 0, j);
    return 0;
}

static void StartShutdown(int idx)
{
    WCHAR q[128], nm[48], ip[20];
    BYTE *b;
    JOB *j;
    HANDLE t;

    lstrcpynW(nm, g_dev[idx].name, 48);
    b = (BYTE *)&g_dev[idx].addr;
    wsprintfW(ip, L"%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
    wsprintfW(q, L"Выключить «%s»?", nm);
    if (MessageBoxW(g_wnd, q, L"WolTray", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2 | MB_TOPMOST | MB_SETFOREGROUND) != IDYES)
        return;

    j = (JOB *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *j);
    if (!j) return;
    lstrcpynW(j->ip, ip, 20);
    lstrcpynW(j->name, nm, 48);
    t = CreateThread(NULL, 0, ShutdownThread, j, 0, NULL);
    if (t) CloseHandle(t);
    else HeapFree(GetProcessHeap(), 0, j);
}

static void ShowMenu(void)
{
    HMENU m = CreatePopupMenu();
    POINT pt;
    int i, pos = 0, cmd;

    RefreshIfStale();
    if (!g_n) {
        AppendMenuW(m, MF_STRING | MF_GRAYED, 0, L"Нет устройств - добавьте через WolTrayManager.exe");
    } else {
        for (i = 0; i < g_n; i++) {
            WCHAR buf[128], nm[48];
            MENUITEMINFOW mi;
            int off = (g_dev[i].online && g_dev[i].canoff);
            lstrcpynW(nm, g_dev[i].name, 48);
            wsprintfW(buf, off ? L"%s - Выключить" : L"%s - Включить", nm);
            ZeroMemory(&mi, sizeof mi);
            mi.cbSize = sizeof mi;
            mi.fMask = MIIM_ID | MIIM_STRING | MIIM_BITMAP;
            mi.wID = off ? 11 + i : 1 + i;
            mi.dwTypeData = buf;
            mi.hbmpItem = g_dev[i].online ? g_bmOn : g_bmOff;
            InsertMenuItemW(m, pos++, TRUE, &mi);
        }
    }
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, 100, L"Выход");

    GetCursorPos(&pt);
    SetForegroundWindow(g_wnd);
    cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_RIGHTALIGN,
                         pt.x, pt.y, 0, g_wnd, NULL);
    PostMessageW(g_wnd, WM_NULL, 0, 0);
    DestroyMenu(m);

    if (cmd == 100) {
        PostMessageW(g_wnd, WM_CLOSE, 0, 0);
    } else if (cmd >= 1 && cmd <= g_n) {
        WCHAR msg[128], nm[40];
        lstrcpynW(nm, g_dev[cmd - 1].name, 40);
        if (SendWol(&g_dev[cmd - 1])) wsprintfW(msg, L"Magic packet отправлен: %s", nm);
        else wsprintfW(msg, L"Не удалось отправить пакет: %s", nm);
        Balloon(msg);
    } else if (cmd >= 11 && cmd < 11 + g_n) {
        StartShutdown(cmd - 11);
    }
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (g_tbc && m == g_tbc) { AddIcon(); return 0; }  /* explorer перезапустился */
    switch (m) {
    case WM_TRAY:
        if (l == WM_MOUSEMOVE) RefreshIfStale();
        else if (l == WM_LBUTTONUP || l == WM_RBUTTONUP) ShowMenu();
        return 0;
    case WM_JOB: {
        JOB *j = (JOB *)l;
        if (j) {
            WCHAR msg[160];
            if (j->code == 0) wsprintfW(msg, L"Команда выключения отправлена: %s", j->name);
            else wsprintfW(msg, L"Не удалось выключить %s (код %u)", j->name, j->code);
            Balloon(msg);
            HeapFree(GetProcessHeap(), 0, j);
        }
        return 0;
    }
    case WM_SETTINGCHANGE:
        if (l && lstrcmpW((LPCWSTR)l, L"ImmersiveColorSet") == 0) ApplyIcon();
        return 0;
    case WM_CLOSE: {
        NOTIFYICONDATAW nd;
        NID(&nd);
        Shell_NotifyIconW(NIM_DELETE, &nd);
        DestroyWindow(h);
        return 0;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE hp, LPWSTR cmd, int show)
{
    WNDCLASSW wc;
    WSADATA wsa;
    MSG msg;
    (void)hp; (void)show;

    if (cmd && wcsstr(cmd, L"/stop")) {
        HWND w = FindWindowW(CLS, NULL);
        if (w) PostMessageW(w, WM_CLOSE, 0, 0);
        return 0;
    }

    CreateMutexW(NULL, FALSE, L"WolTraySingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;

    WSAStartup(MAKEWORD(2, 2), &wsa);

    ZeroMemory(&wc, sizeof wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hi;
    wc.lpszClassName = CLS;
    RegisterClassW(&wc);
    g_wnd = CreateWindowExW(WS_EX_TOOLWINDOW, CLS, L"WolTray", WS_POPUP, 0, 0, 0, 0, NULL, NULL, hi, NULL);
    if (!g_wnd) return 1;

    g_tbc = RegisterWindowMessageW(L"TaskbarCreated");
    g_icon = MakeIcon(IconColor());
    g_bmOn = Dot(0x2ECC71);
    g_bmOff = Dot(0xE53935);
    LoadDevices();
    AddIcon();

    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    WSACleanup();
    return 0;
}
