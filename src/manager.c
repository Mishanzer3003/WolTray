/*
 * WolTrayManager 4.0 - классическое окно (чистый Win32 API) для управления
 * списком устройств WolTray вместо батника.
 *
 *  - список устройств, добавление / изменение / удаление, до 3 штук
 *  - поле MAC с маской: двоеточия ставятся сами после каждой пары символов
 *  - разрешение выключения из трея для каждого устройства
 *  - автозапуск трея, запуск и остановка трея
 *
 * Работает только пока открыто окно, в фоне ничего не делает.
 * Данные лежат в devices.txt рядом с exe: Название|MAC|IP|Порт|Выключение
 */
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define _WIN32_WINNT 0x0601
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

#define CLS_TRAY  L"WolTrayHiddenWnd"
#define CLS_MGR   L"WolTrayManagerWnd"
#define RUNKEY    L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define MAXE      3

enum {
    IDC_LIST = 101, IDC_ADD, IDC_DEL,
    IDC_NAME = 111, IDC_MAC, IDC_IP, IDC_PORT, IDC_OFF, IDC_SAVE, IDC_INFO,
    IDC_AUTO = 121, IDC_START, IDC_STOP, ID_HELPBTN, IDC_STATUS
};

typedef struct {
    WCHAR name[48];
    WCHAR mac[18];
    WCHAR ip[16];
    WCHAR port[8];
    int   off;
} ENT;

static ENT   g_e[MAXE];
static int   g_cnt, g_sel = -1, g_busy, g_dpi = 96;
static WCHAR g_dir[MAX_PATH];
static HWND  g_wnd, h_list, h_name, h_mac, h_ip, h_port, h_off, h_auto, h_status, h_info;
static HFONT g_font;

static int S(int v) { return MulDiv(v, g_dpi, 96); }

/* ---------- иконка окна (та же "кнопка питания", зелёная) ---------- */
static HICON MakeIcon(DWORD rgb)
{
    const int Z = 32;
    BITMAPINFO bi;
    DWORD *px = NULL;
    HDC dc;
    HBITMAP color, mask;
    ICONINFO ii;
    HICON ic;
    int x, y, sx, sy;

    ZeroMemory(&bi, sizeof bi);
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = Z;
    bi.bmiHeader.biHeight = -Z;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    dc = GetDC(NULL);
    color = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void **)&px, NULL, 0);
    ReleaseDC(NULL, dc);
    mask = CreateBitmap(Z, Z, 1, 1, NULL);
    if (!color || !mask || !px) {
        if (color) DeleteObject(color);
        if (mask) DeleteObject(mask);
        return LoadIconW(NULL, IDI_APPLICATION);
    }
    for (y = 0; y < Z; y++) {
        for (x = 0; x < Z; x++) {
            int hit = 0;
            for (sy = 0; sy < 4; sy++) {
                for (sx = 0; sx < 4; sx++) {
                    float u = ((x + (sx + 0.5f) / 4.0f) / Z) * 2.0f - 1.0f;
                    float v = ((y + (sy + 0.5f) / 4.0f) / Z) * 2.0f - 1.0f;
                    float r2 = u * u + v * v;
                    int ring = (r2 >= 0.3364f && r2 <= 0.7744f) && !(u < 0.2f && u > -0.2f && v < 0.0f);
                    int bar  = (u <= 0.1f && u >= -0.1f && v >= -0.95f && v <= 0.05f);
                    if (ring || bar) hit++;
                }
            }
            {
                DWORD a = (DWORD)(hit * 255 / 16);
                DWORD r = ((rgb >> 16) & 0xFF) * a / 255, g = ((rgb >> 8) & 0xFF) * a / 255, b = (rgb & 0xFF) * a / 255;
                px[y * Z + x] = (a << 24) | (r << 16) | (g << 8) | b;
            }
        }
    }
    ii.fIcon = TRUE; ii.xHotspot = 0; ii.yHotspot = 0; ii.hbmMask = mask; ii.hbmColor = color;
    ic = CreateIconIndirect(&ii);
    DeleteObject(color);
    DeleteObject(mask);
    return ic ? ic : LoadIconW(NULL, IDI_APPLICATION);
}

/* ---------- маска MAC: AA:BB:CC:DD:EE:FF ---------- */
static int IsHex(WCHAR c)
{
    return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F');
}

/* оставляет только hex-цифры (до 12), ставит ':' после каждой пары;
   caret - позиция курсора в старом тексте, *nc - в новом */
static void FmtMac(const WCHAR *in, int caret, WCHAR *out, int *nc)
{
    WCHAR d[13];
    int i, n = 0, cd = 0, p = 0, k;

    for (i = 0; in[i] && n < 12; i++) {
        if (IsHex(in[i])) {
            WCHAR c = in[i];
            if (c >= L'a' && c <= L'f') c = (WCHAR)(c - L'a' + L'A');
            if (i < caret) cd++;
            d[n++] = c;
        }
    }
    for (k = 0; k < n; k++) {
        if (k && k % 2 == 0) out[p++] = L':';
        out[p++] = d[k];
    }
    out[p] = 0;
    if (nc) *nc = cd + (cd > 0 ? (cd - 1) / 2 : 0);
}

/* ---------- вспомогательное ---------- */
static void Trim(WCHAR *s)
{
    int n = lstrlenW(s), i = 0;
    while (n && (s[n - 1] == L' ' || s[n - 1] == L'\t')) s[--n] = 0;
    while (s[i] == L' ' || s[i] == L'\t') i++;
    if (i) MoveMemory(s, s + i, (lstrlenW(s + i) + 1) * sizeof(WCHAR));
}

static int IpOk(const WCHAR *s)
{
    int oct = 0, val = 0, nd = 0;
    for (;; s++) {
        if (*s >= L'0' && *s <= L'9') {
            val = val * 10 + (*s - L'0');
            nd++;
            if (nd > 3 || val > 255) return 0;
        } else if (*s == L'.' || *s == 0) {
            if (!nd) return 0;
            oct++;
            if (*s == 0) return oct == 4;
            if (oct >= 4) return 0;
            val = 0; nd = 0;
        } else {
            return 0;
        }
    }
}

static void Err(const WCHAR *t, HWND focus)
{
    MessageBoxW(g_wnd, t, L"WolTray", MB_OK | MB_ICONWARNING);
    if (focus) SetFocus(focus);
}

static void CfgPath(WCHAR *p)
{
    lstrcpyW(p, g_dir);
    lstrcatW(p, L"devices.txt");
}

static int TrayRunning(void) { return FindWindowW(CLS_TRAY, NULL) != NULL; }

static int ExeExists(void)
{
    WCHAR p[MAX_PATH + 16];
    lstrcpyW(p, g_dir);
    lstrcatW(p, L"WolTray.exe");
    return GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES;
}

static void UpdateStatus(void)
{
    if (TrayRunning()) SetWindowTextW(h_status, L"запущена");
    else if (!ExeExists()) SetWindowTextW(h_status, L"WolTray.exe не найден рядом");
    else SetWindowTextW(h_status, L"остановлена");
}

/* ---------- автозапуск ---------- */
static int AutoOn(void)
{
    HKEY k;
    int ok = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUNKEY, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
        ok = (RegQueryValueExW(k, L"WolTray", NULL, NULL, NULL, NULL) == ERROR_SUCCESS);
        RegCloseKey(k);
    }
    return ok;
}

static int AutoSet(int on)
{
    HKEY k;
    int ok = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUNKEY, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return 0;
    if (on) {
        WCHAR v[MAX_PATH + 32];
        wsprintfW(v, L"\"%sWolTray.exe\"", g_dir);
        ok = (RegSetValueExW(k, L"WolTray", 0, REG_SZ, (const BYTE *)v, (lstrlenW(v) + 1) * sizeof(WCHAR)) == ERROR_SUCCESS);
    } else {
        LONG r = RegDeleteValueW(k, L"WolTray");
        ok = (r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND);
    }
    RegCloseKey(k);
    return ok;
}

/* ---------- чтение / запись devices.txt ---------- */
static void LoadFile(void)
{
    WCHAR path[MAX_PATH + 16];
    static WCHAR w[8192];
    char buf[8192];
    HANDLE f;
    DWORD n = 0;
    int off, wl;
    WCHAR *p;

    g_cnt = 0;
    CfgPath(path);
    f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    if (!ReadFile(f, buf, sizeof buf - 1, &n, NULL)) n = 0;
    CloseHandle(f);
    if (!n) return;

    off = (n >= 3 && (BYTE)buf[0] == 0xEF && (BYTE)buf[1] == 0xBB && (BYTE)buf[2] == 0xBF) ? 3 : 0;
    wl = MultiByteToWideChar(CP_UTF8, 0, buf + off, (int)n - off, w, 8191);
    if (wl <= 0) return;
    w[wl] = 0;

    p = w;
    while (*p && g_cnt < MAXE) {
        WCHAR *line = p, *fld[5], *q;
        int L, k;
        ENT *e;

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

        e = &g_e[g_cnt];
        ZeroMemory(e, sizeof *e);
        lstrcpynW(e->name, fld[0], 48);
        FmtMac(fld[1], 0, e->mac, NULL);
        lstrcpynW(e->ip, fld[2], 16);
        lstrcpynW(e->port, (k >= 4 && fld[3][0]) ? fld[3] : L"3389", 8);
        e->off = (k >= 5 && fld[4][0] == L'1') ? 1 : 0;
        g_cnt++;
    }
}

static int SaveFile(void)
{
    static WCHAR w[2048];
    static char u[8192];
    WCHAR path[MAX_PATH + 16], tmp[MAX_PATH + 32];
    HANDLE f;
    DWORD wr = 0;
    int i, n;
    BOOL ok;

    w[0] = 0;
    for (i = 0; i < g_cnt; i++) {
        WCHAR line[200];
        wsprintfW(line, L"%s|%s|%s|%s|%d\r\n", g_e[i].name, g_e[i].mac, g_e[i].ip, g_e[i].port, g_e[i].off);
        lstrcatW(w, line);
    }
    n = WideCharToMultiByte(CP_UTF8, 0, w, -1, u, sizeof u, NULL, NULL);
    if (n <= 0) return 0;
    n--;

    CfgPath(path);
    lstrcpyW(tmp, path);
    lstrcatW(tmp, L".tmp");
    f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    ok = WriteFile(f, u, (DWORD)n, &wr, NULL) && wr == (DWORD)n;
    CloseHandle(f);
    if (!ok) { DeleteFileW(tmp); return 0; }
    return MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING) ? 1 : 0;
}

/* ---------- поля формы ---------- */
static void RefreshList(void)
{
    int i;
    SendMessageW(h_list, LB_RESETCONTENT, 0, 0);
    for (i = 0; i < g_cnt; i++) SendMessageW(h_list, LB_ADDSTRING, 0, (LPARAM)g_e[i].name);
    if (g_sel >= 0 && g_sel < g_cnt) SendMessageW(h_list, LB_SETCURSEL, g_sel, 0);
}

static void FillFields(int i)
{
    g_busy = 1;
    SetWindowTextW(h_name, g_e[i].name);
    SetWindowTextW(h_mac, g_e[i].mac);
    SetWindowTextW(h_ip, g_e[i].ip);
    SetWindowTextW(h_port, g_e[i].port);
    SendMessageW(h_off, BM_SETCHECK, g_e[i].off ? BST_CHECKED : BST_UNCHECKED, 0);
    g_busy = 0;
}

static void ClearFields(void)
{
    g_busy = 1;
    SetWindowTextW(h_name, L"");
    SetWindowTextW(h_mac, L"");
    SetWindowTextW(h_ip, L"");
    SetWindowTextW(h_port, L"3389");
    SendMessageW(h_off, BM_SETCHECK, BST_UNCHECKED, 0);
    g_busy = 0;
}

static int ReadFields(ENT *e)
{
    WCHAR b[64];
    int i, v = 0;

    ZeroMemory(e, sizeof *e);
    GetWindowTextW(h_name, e->name, 48);
    Trim(e->name);
    if (!e->name[0]) { Err(L"Введите название устройства.", h_name); return 0; }
    for (i = 0; e->name[i]; i++) {
        if (e->name[i] == L'|' || e->name[i] < 32) {
            Err(L"В названии нельзя использовать символ | и управляющие символы.", h_name);
            return 0;
        }
    }
    if (e->name[0] == L'#') { Err(L"Название не должно начинаться с #.", h_name); return 0; }

    GetWindowTextW(h_mac, b, 64);
    if (lstrlenW(b) != 17) { Err(L"MAC-адрес должен состоять из 12 символов: цифры 0-9 и буквы A-F.", h_mac); return 0; }
    lstrcpynW(e->mac, b, 18);

    GetWindowTextW(h_ip, b, 64);
    Trim(b);
    if (!IpOk(b)) { Err(L"Неверный IPv4-адрес. Пример: 192.168.0.20", h_ip); return 0; }
    lstrcpynW(e->ip, b, 16);

    GetWindowTextW(h_port, b, 64);
    Trim(b);
    if (!b[0]) lstrcpyW(b, L"3389");
    for (i = 0; b[i]; i++) {
        if (b[i] < L'0' || b[i] > L'9' || i > 4) { v = 99999; break; }
        v = v * 10 + (b[i] - L'0');
    }
    if (v > 65535) { Err(L"Порт: число от 0 до 65535 (0 = проверять обычным ping).", h_port); return 0; }
    wsprintfW(e->port, L"%d", v);

    e->off = (SendMessageW(h_off, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
    return 1;
}

static void SetInfo(const WCHAR *t) { SetWindowTextW(h_info, t); }

/* ---------- действия ---------- */
static void DoAdd(void)
{
    if (g_cnt >= MAXE) {
        MessageBoxW(g_wnd, L"Лимит - 3 устройства. Сначала удалите одно.", L"WolTray", MB_OK | MB_ICONINFORMATION);
        return;
    }
    g_sel = -1;
    SendMessageW(h_list, LB_SETCURSEL, (WPARAM)-1, 0);
    ClearFields();
    SetInfo(L"Новое устройство: заполните поля и нажмите \"Сохранить\".");
    SetFocus(h_name);
}

static void DoSave(void)
{
    ENT e;
    int idx;
    if (!ReadFields(&e)) return;
    idx = g_sel;
    if (idx < 0) {
        if (g_cnt >= MAXE) {
            MessageBoxW(g_wnd, L"Лимит - 3 устройства. Сначала удалите одно.", L"WolTray", MB_OK | MB_ICONINFORMATION);
            return;
        }
        idx = g_cnt++;
    }
    g_e[idx] = e;
    if (!SaveFile()) {
        MessageBoxW(g_wnd, L"Не удалось записать devices.txt (нет доступа к папке?).", L"WolTray", MB_OK | MB_ICONERROR);
        LoadFile();
        if (g_sel >= g_cnt) g_sel = -1;
        RefreshList();
        return;
    }
    g_sel = idx;
    RefreshList();
    SetInfo(L"Сохранено. Трей подхватит изменения сам.");
}

static void DoDel(void)
{
    WCHAR q[128];
    int i;
    if (g_sel < 0 || g_sel >= g_cnt) {
        MessageBoxW(g_wnd, L"Выберите устройство в списке.", L"WolTray", MB_OK | MB_ICONINFORMATION);
        return;
    }
    wsprintfW(q, L"Удалить устройство «%s»?", g_e[g_sel].name);
    if (MessageBoxW(g_wnd, q, L"WolTray", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
    for (i = g_sel; i < g_cnt - 1; i++) g_e[i] = g_e[i + 1];
    g_cnt--;
    if (!SaveFile()) {
        MessageBoxW(g_wnd, L"Не удалось записать devices.txt.", L"WolTray", MB_OK | MB_ICONERROR);
        LoadFile();
    }
    g_sel = -1;
    RefreshList();
    ClearFields();
    SetInfo(L"Удалено.");
}

static void DoStart(void)
{
    WCHAR p[MAX_PATH + 16];
    if (!ExeExists()) { UpdateStatus(); MessageBoxW(g_wnd, L"Не найден WolTray.exe рядом с этой программой.", L"WolTray", MB_OK | MB_ICONWARNING); return; }
    if (!TrayRunning()) {
        lstrcpyW(p, g_dir);
        lstrcatW(p, L"WolTray.exe");
        ShellExecuteW(NULL, L"open", p, NULL, g_dir, SW_SHOWNORMAL);
        Sleep(600);
    }
    UpdateStatus();
}

static void DoStop(void)
{
    HWND w = FindWindowW(CLS_TRAY, NULL);
    if (w) { PostMessageW(w, WM_CLOSE, 0, 0); Sleep(400); }
    UpdateStatus();
}

static void DoAuto(void)
{
    int want = (SendMessageW(h_auto, BM_GETCHECK, 0, 0) == BST_CHECKED);
    if (want && !ExeExists()) {
        MessageBoxW(g_wnd, L"Не найден WolTray.exe рядом с этой программой.", L"WolTray", MB_OK | MB_ICONWARNING);
        SendMessageW(h_auto, BM_SETCHECK, BST_UNCHECKED, 0);
        return;
    }
    if (!AutoSet(want)) {
        MessageBoxW(g_wnd, L"Не удалось изменить автозапуск.", L"WolTray", MB_OK | MB_ICONERROR);
        SendMessageW(h_auto, BM_SETCHECK, AutoOn() ? BST_CHECKED : BST_UNCHECKED, 0);
    }
}

static void DoHelp(void)
{
    MessageBoxW(g_wnd,
        L"Подготовка устройства к удалённому выключению.\n"
        L"Один раз на САМОМ устройстве, в командной строке от имени администратора:\n\n"
        L"sc config RemoteRegistry start= auto\n"
        L"net start RemoteRegistry\n"
        L"reg add HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System /v LocalAccountTokenFilterPolicy /t REG_DWORD /d 1 /f\n\n"
        L"Логин и пароль локального пользователя на устройстве должны совпадать с этим ПК. "
        L"Если нет, сохраните доступ на этом ПК командой:\n"
        L"cmdkey /add:IP_УСТРОЙСТВА /user:ЛОГИН /pass:ПАРОЛЬ\n\n"
        L"Проверка с этого ПК (выключение через 60 секунд):\n"
        L"shutdown /s /m \\\\IP_УСТРОЙСТВА /t 60\n"
        L"Отмена: shutdown /a /m \\\\IP_УСТРОЙСТВА\n\n"
        L"Потом отметьте для устройства \"Разрешить выключение из трея\".\n"
        L"(Ctrl+C копирует этот текст.)",
        L"Как подготовить устройство к выключению", MB_OK | MB_ICONINFORMATION);
}

/* ---------- окно ---------- */
static HWND Mk(DWORD ex, LPCWSTR cls, LPCWSTR txt, DWORD style, int x, int y, int w, int h, int id)
{
    return CreateWindowExW(ex, cls, txt, WS_CHILD | WS_VISIBLE | style,
                           S(x), S(y), S(w), S(h), g_wnd, (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
}

static BOOL CALLBACK SetFontProc(HWND h, LPARAM l)
{
    (void)l;
    SendMessageW(h, WM_SETFONT, (WPARAM)g_font, TRUE);
    return TRUE;
}

static void CreateControls(void)
{
    const DWORD TAB = WS_TABSTOP;

    Mk(0, L"STATIC", L"Устройства (до 3):", 0, 12, 12, 190, 16, 0);
    h_list = Mk(WS_EX_CLIENTEDGE, L"LISTBOX", L"", LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | TAB, 12, 32, 190, 140, IDC_LIST);
    Mk(0, L"BUTTON", L"Добавить", BS_PUSHBUTTON | TAB, 12, 180, 92, 26, IDC_ADD);
    Mk(0, L"BUTTON", L"Удалить", BS_PUSHBUTTON | TAB, 110, 180, 92, 26, IDC_DEL);

    Mk(0, L"BUTTON", L"Устройство", BS_GROUPBOX, 216, 10, 332, 204, 0);
    Mk(0, L"STATIC", L"Название:", 0, 230, 40, 100, 16, 0);
    h_name = Mk(WS_EX_CLIENTEDGE, L"EDIT", L"", ES_AUTOHSCROLL | TAB, 340, 36, 196, 22, IDC_NAME);
    Mk(0, L"STATIC", L"MAC-адрес:", 0, 230, 72, 100, 16, 0);
    h_mac = Mk(WS_EX_CLIENTEDGE, L"EDIT", L"", ES_AUTOHSCROLL | TAB, 340, 68, 196, 22, IDC_MAC);
    Mk(0, L"STATIC", L"IP-адрес:", 0, 230, 104, 100, 16, 0);
    h_ip = Mk(WS_EX_CLIENTEDGE, L"EDIT", L"", ES_AUTOHSCROLL | TAB, 340, 100, 196, 22, IDC_IP);
    Mk(0, L"STATIC", L"Порт проверки:", 0, 230, 136, 108, 16, 0);
    h_port = Mk(WS_EX_CLIENTEDGE, L"EDIT", L"3389", ES_AUTOHSCROLL | ES_NUMBER | TAB, 340, 132, 60, 22, IDC_PORT);
    Mk(0, L"STATIC", L"обычно 3389, 0 = ping", 0, 408, 136, 136, 16, 0);
    h_off = Mk(0, L"BUTTON", L"Разрешить выключение из трея", BS_AUTOCHECKBOX | TAB, 230, 164, 306, 20, IDC_OFF);
    h_info = Mk(0, L"STATIC", L"", 0, 230, 190, 200, 16, IDC_INFO);
    Mk(0, L"BUTTON", L"Сохранить", BS_PUSHBUTTON | TAB, 440, 184, 96, 24, IDC_SAVE);

    Mk(0, L"STATIC", L"", SS_ETCHEDHORZ, 12, 224, 536, 2, 0);

    Mk(0, L"STATIC", L"Программа в трее:", 0, 12, 238, 112, 16, 0);
    h_status = Mk(0, L"STATIC", L"", 0, 126, 238, 220, 16, IDC_STATUS);
    h_auto = Mk(0, L"BUTTON", L"Запускать вместе с Windows", BS_AUTOCHECKBOX | TAB, 12, 264, 250, 20, IDC_AUTO);
    Mk(0, L"BUTTON", L"Запустить", BS_PUSHBUTTON | TAB, 276, 260, 130, 26, IDC_START);
    Mk(0, L"BUTTON", L"Остановить", BS_PUSHBUTTON | TAB, 412, 260, 136, 26, IDC_STOP);
    Mk(0, L"BUTTON", L"Как подготовить устройство к выключению", BS_PUSHBUTTON | TAB, 12, 296, 300, 26, ID_HELPBTN);

    SendMessageW(h_name, EM_LIMITTEXT, 47, 0);
    SendMessageW(h_mac, EM_LIMITTEXT, 40, 0);
    SendMessageW(h_ip, EM_LIMITTEXT, 15, 0);
    SendMessageW(h_port, EM_LIMITTEXT, 5, 0);

    EnumChildWindows(g_wnd, SetFontProc, 0);
}

static void OnMacChange(void)
{
    WCHAR in[64], out[64];
    DWORD st = 0, en = 0;
    int nc = 0;

    if (g_busy) return;
    GetWindowTextW(h_mac, in, 64);
    SendMessageW(h_mac, EM_GETSEL, (WPARAM)&st, (LPARAM)&en);
    FmtMac(in, (int)st, out, &nc);
    if (lstrcmpW(in, out) != 0) {
        g_busy = 1;
        SetWindowTextW(h_mac, out);
        SendMessageW(h_mac, EM_SETSEL, nc, nc);
        g_busy = 0;
    }
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_CREATE:
        g_wnd = h;
        CreateControls();
        LoadFile();
        g_sel = g_cnt ? 0 : -1;
        RefreshList();
        if (g_sel >= 0) FillFields(g_sel); else ClearFields();
        SendMessageW(h_auto, BM_SETCHECK, AutoOn() ? BST_CHECKED : BST_UNCHECKED, 0);
        UpdateStatus();
        return 0;
    case WM_COMMAND: {
        int id = LOWORD(w), ev = HIWORD(w);
        if (id == IDC_MAC && ev == EN_CHANGE) { OnMacChange(); return 0; }
        if (id == IDC_LIST && ev == LBN_SELCHANGE) {
            int i = (int)SendMessageW(h_list, LB_GETCURSEL, 0, 0);
            if (i >= 0 && i < g_cnt) { g_sel = i; FillFields(i); SetInfo(L""); }
            return 0;
        }
        if (ev == BN_CLICKED) {
            switch (id) {
            case IDC_ADD:   DoAdd(); break;
            case IDC_DEL:   DoDel(); break;
            case IDC_SAVE:  DoSave(); break;
            case IDC_AUTO:  DoAuto(); break;
            case IDC_START: DoStart(); break;
            case IDC_STOP:  DoStop(); break;
            case ID_HELPBTN:  DoHelp(); break;
            }
        }
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE hp, LPWSTR cmd, int show)
{
    WNDCLASSW wc;
    NONCLIENTMETRICSW ncm;
    RECT rc;
    HDC dc;
    HICON ic;
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    MSG msg;
    WCHAR *sl;
    (void)hp; (void)cmd;

    SetProcessDPIAware();
    dc = GetDC(NULL);
    g_dpi = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(NULL, dc);
    if (g_dpi < 96) g_dpi = 96;

    GetModuleFileNameW(NULL, g_dir, MAX_PATH);
    sl = wcsrchr(g_dir, L'\\');
    if (sl) sl[1] = 0;

    ZeroMemory(&ncm, sizeof ncm);
    ncm.cbSize = sizeof ncm;
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0)) g_font = CreateFontIndirectW(&ncm.lfMessageFont);
    if (!g_font) g_font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);

    ic = MakeIcon(0x2ECC71);

    ZeroMemory(&wc, sizeof wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hi;
    wc.hIcon = ic;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = CLS_MGR;
    RegisterClassW(&wc);

    rc.left = 0; rc.top = 0; rc.right = S(560); rc.bottom = S(336);
    AdjustWindowRect(&rc, style, FALSE);
    {
        int ww = rc.right - rc.left, wh = rc.bottom - rc.top;
        int x = (GetSystemMetrics(SM_CXSCREEN) - ww) / 2, y = (GetSystemMetrics(SM_CYSCREEN) - wh) / 2;
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        g_wnd = CreateWindowExW(WS_EX_CONTROLPARENT, CLS_MGR, L"WolTray 4.0 - устройства", style,
                                x, y, ww, wh, NULL, NULL, hi, NULL);
    }
    if (!g_wnd) return 1;
    SendMessageW(g_wnd, WM_SETICON, ICON_BIG, (LPARAM)ic);
    SendMessageW(g_wnd, WM_SETICON, ICON_SMALL, (LPARAM)ic);
    ShowWindow(g_wnd, show ? show : SW_SHOWNORMAL);
    UpdateWindow(g_wnd);

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(g_wnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    return 0;
}
