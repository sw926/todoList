/* main.c — SimpleTodo 待办清单（纯 Win32，无外部依赖）
 *
 * 功能：
 *  - 主界面：checkList + 添加按钮（极简）
 *  - 勾选后加删除线并置灰，不消失
 *  - 双击 / 回车 / 右键菜单打开详情：详细描述 + 多条本地文件/文件夹链接
 *  - 链接单击即用系统默认方式打开；右键菜单可移除
 *  - 关闭窗口 = 隐藏到系统托盘，托盘右键可退出，长期后台运行
 *  - 单实例；数据存于 %APPDATA%\SimpleTodo\todo.md（Markdown），环境变量 SIMPLETODO_DATA_DIR
 *    指向一个目录时改存到那里
 *
 * 命令行：
 *   SimpleTodo.exe             启动；已有实例时把它的窗口调到前面
 *   SimpleTodo.exe --hidden    启动后不显示窗口，直接驻留托盘（给开机自启用）
 *   SimpleTodo.exe --exit      让正在运行的实例保存并退出
 *
 * 启动与数据的稳健性（都是踩过坑的）：
 *  - 应用清单（RT_MANIFEST #1）里只放 DPI 感知、UAC 等进程级设置，不放公共控件依赖：
 *    依赖解析失败时加载器会在进程启动前就报"并行配置不正确"。公共控件 v6 的依赖放在
 *    #2，启动后用 CreateActCtx 激活；激活不了就退回系统自带的旧版公共控件。
 *  - Win10 1607 才有的 API（GetDpiForWindow 等）动态获取，更早的系统自动回退。
 *  - 数据文件读不出来时进入只读模式，不用空列表覆盖它；保存失败会明确提示。
 *  - todo.md 在程序之外被修改过：窗口回到前台时自动重新读取；保存前发现被改过则先备份。
 */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#include "resource.h"
#include "store.h"

#ifndef GET_X_LPARAM
#define GET_X_LPARAM(lp)  ((int)(short)LOWORD(lp))
#define GET_Y_LPARAM(lp)  ((int)(short)HIWORD(lp))
#endif
#define GET_WHEEL_DELTA(lp) ((short)HIWORD(lp))

#define COUNT_OF(a) (sizeof(a) / sizeof((a)[0]))

/* ---------- 常量 ---------- */
#define APP_CLASS        L"SimpleTodoMainWnd"
#define LINKVIEW_CLASS   L"SimpleTodoLinkView"   /* 只能是 ASCII：它也写在 res.rc 里 */
#define APP_TITLE        L"待办清单"
#define DATA_DIR         L"SimpleTodo"
#define DATA_FILE        L"todo.md"
#define BACKUP_FILE      L"todo.backup.md"
#define LEGACY_FILE      L"todos.txt"            /* v1.0.0 的数据文件，首次运行自动迁移 */
#define MUTEX_NAME       L"Local\\SimpleTodo.Instance"

#define MAX_TEXT 512   /* 一句话描述的最大长度（UTF-16 码元） */

/* 尺寸：96 DPI 下的像素，经 px() 按当前显示器缩放 */
#define DEF_WIN_W   420
#define DEF_WIN_H   640
#define MIN_WIN_W   320
#define MIN_WIN_H   260
#define BAR_H       48
#define HINT_H      18

#define WM_APP_TRAY    (WM_APP + 1)   /* 托盘图标回调，lParam = 鼠标消息 */
#define WM_APP_SHOW    (WM_APP + 2)   /* 第二实例：把窗口调到前面 */
#define WM_APP_EXIT    (WM_APP + 3)   /* 第二实例 --exit：保存并退出 */
#define WM_APP_ACTION  (WM_APP + 4)   /* 延后执行的动作：wParam = ACT_*，lParam = 任务索引 */

/* 动作编号。前四个同时用作右键菜单的命令 ID。 */
enum {
    ACT_DETAIL = 1,
    ACT_EDIT = 2,
    ACT_TOGGLE = 3,
    ACT_DELETE = 4,
    ACT_ADD = 5,
    ACT_RELOAD = 10,        /* 窗口回到前台：数据文件若被外部改过则重新读取 */
    ACT_WARN_READONLY = 11
};

/* LinkView 自定义控件的消息 */
#define LM_ADDLINK   (WM_USER + 1)   /* lParam = const wchar_t *，控件自己复制 */
#define LM_CLEAR     (WM_USER + 2)
#define LM_COUNT     (WM_USER + 3)
#define LM_GETLINK   (WM_USER + 4)   /* wParam = 索引，返回 const wchar_t * */

/* ---------- 全局状态 ---------- */
static HINSTANCE g_hi;
static HWND g_main, g_list, g_btn_add, g_hint, g_empty;
static HFONT g_font, g_font_strike, g_font_bold;
static HBRUSH g_bar_brush, g_line_brush;
static HICON g_tray_icon;
static UINT g_dpi = USER_DEFAULT_SCREEN_DPI;
static UINT g_sys_dpi = USER_DEFAULT_SCREEN_DPI;
static int g_font_pt = 9;
static wchar_t g_font_face[LF_FACESIZE] = L"Microsoft YaHei UI";

static Store g_store;
static int g_pos[POS_N] = { -1, -1, -1, -1, 0, -1 };  /* 窗口位置（持久化） */
static BOOL g_placed;         /* 启动时数据文件里有可用的窗口位置 */
static BOOL g_loading;        /* 正在整体重载列表：忽略 LVN_ITEMCHANGED */
static int g_modal;           /* 当前打开着的模态对话框个数 */
static BOOL g_readonly;       /* 数据文件读不出来：不写，避免覆盖 */
static BOOL g_save_failed;    /* 上次保存失败：连续失败只提示一次 */
static BOOL g_hidden_once;    /* 本次运行是否已经提示过"已收起到托盘" */

static char g_data_path[1024];             /* UTF-8 */
static char g_legacy_path[1024];           /* UTF-8 */
static wchar_t g_data_path_w[1024];
static wchar_t g_backup_path_w[1024];
static FILETIME g_file_time;               /* 上次由本程序读/写之后的数据文件状态 */
static DWORD g_file_size;
static BOOL g_file_known;

static UINT g_msg_taskbar_created;
static wchar_t g_dlgtext[MAX_TEXT];        /* 添加 / 编辑对话框的文本 */
static BOOL g_dlg_editing;

/* ---------- 排查日志 ---------- */

/* 设置环境变量 SIMPLETODO_LOG=<文件路径> 时，把关键步骤追加写进去（UTF-8，每行一条）。
 * 不设置时什么都不做。 */
static FILE *g_log;

static void trace(const char *fmt, ...)
{
    if (!g_log) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    fputc('\n', g_log);
    fflush(g_log);
    va_end(ap);
}

static void trace_open(void)
{
    wchar_t path[1024];
    DWORD n = GetEnvironmentVariableW(L"SIMPLETODO_LOG", path, COUNT_OF(path));
    if (n > 0 && n < COUNT_OF(path)) g_log = _wfopen(path, L"a");
}

/* ---------- 小工具 ---------- */

static wchar_t *u2w(const char *s)
{
    if (!s) s = "";
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t *w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

static char *w2u(const wchar_t *s)
{
    if (!s) s = L"";
    int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, NULL, 0, NULL, NULL);
    if (n <= 0) return NULL;
    char *c = (char *)malloc((size_t)n);
    if (c) WideCharToMultiByte(CP_UTF8, 0, s, -1, c, n, NULL, NULL);
    return c;
}

static wchar_t *xwcsdup(const wchar_t *s)
{
    size_t n = (wcslen(s) + 1) * sizeof(wchar_t);
    wchar_t *p = (wchar_t *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

/* 96 DPI 像素 → 当前显示器像素 */
static int px(int v96)
{
    return MulDiv(v96, (int)g_dpi, USER_DEFAULT_SCREEN_DPI);
}

/* 取当前显示器下更合适的系统度量（GetSystemMetrics 本身只按系统 DPI） */
static int metric(int index)
{
    return MulDiv(GetSystemMetrics(index), (int)g_dpi, (int)g_sys_dpi);
}

static void trim_ws(wchar_t *s)
{
    size_t n = wcslen(s);
    while (n && iswspace((wint_t)s[n - 1])) s[--n] = 0;
    size_t i = 0;
    while (s[i] && iswspace((wint_t)s[i])) i++;
    if (i) memmove(s, s + i, (n - i + 1) * sizeof(wchar_t));
}

/* 文本框里的换行是 \r\n，数据层统一用 \n */
static void crlf_to_lf(wchar_t *s)
{
    size_t j = 0;
    for (size_t i = 0; s[i]; i++)
        if (s[i] != L'\r') s[j++] = s[i];
    s[j] = 0;
}

/* 数据层的 \n → 文本框需要的 \r\n；返回 malloc 的副本 */
static wchar_t *lf_to_crlf(const wchar_t *s)
{
    size_t n = 1;
    for (const wchar_t *p = s; *p; p++) n += (*p == L'\n') ? 2 : 1;
    wchar_t *out = (wchar_t *)malloc(n * sizeof(wchar_t));
    if (!out) return NULL;
    size_t j = 0;
    for (const wchar_t *p = s; *p; p++) {
        if (*p == L'\n') out[j++] = L'\r';
        out[j++] = *p;
    }
    out[j] = 0;
    return out;
}

/* ---------- DPI、字体、图标 ---------- */

static UINT system_dpi(void)
{
    HDC dc = GetDC(NULL);
    UINT d = dc ? (UINT)GetDeviceCaps(dc, LOGPIXELSX) : 0;
    if (dc) ReleaseDC(NULL, dc);
    return d ? d : USER_DEFAULT_SCREEN_DPI;
}

/* GetDpiForWindow（Win10 1607+）：按窗口所在显示器返回 DPI。
 * 更早的系统没有这个导出，所以动态获取，取不到就回退到系统 DPI。 */
static UINT dpi_for_window(HWND hwnd)
{
    static UINT (WINAPI *fn)(HWND) = NULL;
    static BOOL tried = FALSE;
    if (!tried) {
        tried = TRUE;
        fn = (UINT (WINAPI *)(HWND))(void (*)(void))
             GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
    }
    if (fn) {
        UINT d = fn(hwnd);
        if (d) return d;
    }
    return g_sys_dpi;
}

/* Per-Monitor V1（Win10 1703 以前的回退模式）需要手动打开非客户区缩放；V2 由系统自动处理。 */
static void enable_nonclient_scaling(HWND hwnd)
{
    static BOOL (WINAPI *fn)(HWND) = NULL;
    static BOOL tried = FALSE;
    if (!tried) {
        tried = TRUE;
        fn = (BOOL (WINAPI *)(HWND))(void (*)(void))
             GetProcAddress(GetModuleHandleW(L"user32.dll"), "EnableNonClientDpiScaling");
    }
    if (fn) fn(hwnd);
}

/* 用系统消息字体：中文 Windows 上是微软雅黑，英文上是 Segoe UI，跟随系统的字体大小设置。
 * 字号换算成磅值保存，之后按窗口所在显示器的 DPI 重新创建。 */
static void load_system_font(void)
{
    NONCLIENTMETRICSW ncm;
    memset(&ncm, 0, sizeof(ncm));
    ncm.cbSize = sizeof(ncm);
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0) &&
        ncm.lfMessageFont.lfHeight < 0) {
        g_font_pt = MulDiv(-ncm.lfMessageFont.lfHeight, 72, (int)g_sys_dpi);
        wcsncpy(g_font_face, ncm.lfMessageFont.lfFaceName, LF_FACESIZE - 1);
        g_font_face[LF_FACESIZE - 1] = 0;
    }
    if (g_font_pt < 6 || g_font_pt > 48) g_font_pt = 9;
    if (!g_font_face[0]) wcscpy(g_font_face, L"Microsoft YaHei UI");
}

static HFONT create_font(int weight, BOOL strike)
{
    LOGFONTW lf;
    memset(&lf, 0, sizeof(lf));
    lf.lfHeight = -MulDiv(g_font_pt, (int)g_dpi, 72);
    lf.lfWeight = weight;
    lf.lfStrikeOut = strike;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcsncpy(lf.lfFaceName, g_font_face, LF_FACESIZE - 1);
    return CreateFontIndirectW(&lf);
}

static void make_fonts(void)
{
    if (g_font) DeleteObject(g_font);
    if (g_font_strike) DeleteObject(g_font_strike);
    if (g_font_bold) DeleteObject(g_font_bold);
    g_font = create_font(FW_NORMAL, FALSE);
    g_font_strike = create_font(FW_NORMAL, TRUE);
    g_font_bold = create_font(FW_SEMIBOLD, FALSE);
}

static void apply_fonts(void)
{
    SendMessageW(g_list, WM_SETFONT, (WPARAM)g_font, TRUE);
    SendMessageW(g_btn_add, WM_SETFONT, (WPARAM)g_font, TRUE);
    SendMessageW(g_empty, WM_SETFONT, (WPARAM)g_font, TRUE);
    SendMessageW(g_hint, WM_SETFONT, (WPARAM)g_font, TRUE);
}

static HICON load_app_icon(int size)
{
    return (HICON)LoadImageW(g_hi, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, size, size, 0);
}

/* 标题栏 / 任务栏图标：按当前 DPI 的尺寸从多尺寸图标里取最合适的一张 */
static void update_icons(HWND hwnd)
{
    HICON big = load_app_icon(GetSystemMetrics(SM_CXICON));
    HICON small = load_app_icon(GetSystemMetrics(SM_CXSMICON));
    HICON old;
    if (big) {
        old = (HICON)SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)big);
        if (old) DestroyIcon(old);
    }
    if (small) {
        old = (HICON)SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)small);
        if (old) DestroyIcon(old);
    }
}

/* ---------- 公共控件 ---------- */

static HANDLE g_actctx = NULL;          /* 公共控件 v6 的激活上下文，进程存活期间保持激活 */
static ULONG_PTR g_actctx_cookie = 0;

#ifdef _WIN64
#define OUR_ARCH L"amd64"
#else
#define OUR_ARCH L"x86"
#endif

/* WinSxS 里的目录名：amd64_microsoft.windows.common-controls_<公钥令牌>_6.0.26100.33648_none_<哈希>
 * 清单 #2 里写的是微软公布的令牌 6595b64190cc5063；有的系统版本给程序集换了签名令牌，
 * 按清单激活会报 14001（找不到程序集）。这里从系统实际安装的目录名里读出令牌。 */
static BOOL find_comctl6_token(wchar_t *token, size_t n)
{
    static const wchar_t prefix[] = OUR_ARCH L"_microsoft.windows.common-controls_";
    wchar_t win[MAX_PATH], spec[MAX_PATH * 2];
    UINT k = GetWindowsDirectoryW(win, COUNT_OF(win));
    if (!k || k >= COUNT_OF(win)) return FALSE;
    swprintf(spec, COUNT_OF(spec), L"%ls\\WinSxS\\%ls*", win, prefix);

    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(spec, &fd);
    if (h == INVALID_HANDLE_VALUE) return FALSE;

    /* 有多个 6.x 版本时取最高的 */
    unsigned long long best = 0;
    BOOL found = FALSE;
    do {
        const wchar_t *p = fd.cFileName + COUNT_OF(prefix) - 1;     /* 令牌开始的地方 */
        unsigned long long v = 0, part = 0;
        int digits = 0, ok = 1;
        for (; *p && *p != L'_'; p++) {                              /* 16 位十六进制令牌 */
            int d = (*p >= L'0' && *p <= L'9') ? *p - L'0'
                   : (*p >= L'a' && *p <= L'f') ? *p - L'a' + 10
                   : (*p >= L'A' && *p <= L'F') ? *p - L'A' + 10 : -1;
            if (d < 0) { ok = 0; break; }
            digits++;
        }
        if (!ok || digits != 16 || *p != L'_' || p[1] != L'6' || p[2] != L'.') continue;
        const wchar_t *start = p - 16;
        for (p += 1; *p; p++) {                                      /* 版本号：点分十进制 */
            if (*p >= L'0' && *p <= L'9') part = part * 10 + (unsigned)(*p - L'0');
            else if (*p == L'_') break;
            else if (*p == L'.') { v = v * 1000000 + part; part = 0; }
            else { ok = 0; break; }
        }
        if (!ok) continue;
        v = v * 1000000 + part;
        if (!found || v > best) {
            best = v;
            found = TRUE;
            wcsncpy(token, start, n - 1);                           /* 只要 16 位令牌 */
            token[n - 1] = 0;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return found;
}

/* 公共控件 v6 的激活上下文：先按嵌入的清单 #2；失败再按程序集名称（令牌取自系统）。 */
static HANDLE create_comctl6_context(wchar_t *via, size_t via_n)
{
    ACTCTXW act;
    memset(&act, 0, sizeof(act));
    act.cbSize = sizeof(act);
    act.dwFlags = ACTCTX_FLAG_RESOURCE_NAME_VALID | ACTCTX_FLAG_HMODULE_VALID;
    act.hModule = g_hi;
    act.lpResourceName = MAKEINTRESOURCEW(IDR_MANIFEST_COMCTL);

    HANDLE ctx = CreateActCtxW(&act);
    if (ctx != INVALID_HANDLE_VALUE) {
        wcsncpy(via, L"embedded manifest", via_n - 1);
        via[via_n - 1] = 0;
        return ctx;
    }

    wchar_t token[17] = L"";
    if (find_comctl6_token(token, COUNT_OF(token))) {
        wchar_t name[256];
        swprintf(name, COUNT_OF(name),
                 L"Microsoft.Windows.Common-Controls,type=\"win32\",version=\"6.0.0.0\","
                 L"processorArchitecture=\"%ls\",publicKeyToken=\"%ls\"", OUR_ARCH, token);
        memset(&act, 0, sizeof(act));
        act.cbSize = sizeof(act);
        act.dwFlags = ACTCTX_FLAG_SOURCE_IS_ASSEMBLYREF;
        act.lpSource = name;
        ctx = CreateActCtxW(&act);
        if (ctx != INVALID_HANDLE_VALUE) {
            swprintf(via, via_n, L"assembly name, token %ls", token);
            return ctx;
        }
        trace("comctl6: token %ls found, but activation by assembly name failed with error %lu",
              token, GetLastError());
    } else {
        trace("comctl6: no %ls Common-Controls 6.x assembly found in WinSxS", OUR_ARCH);
    }
    via[0] = 0;
    return INVALID_HANDLE_VALUE;
}

/* 注册本程序用到的公共控件类（列表视图、工具提示）。
 *
 * 公共控件 v6 的依赖不在应用清单 #1 里，而是启动后在这里激活：这样即使系统解析不了
 * 并行程序集，进程也能启动。comctl32.dll 不能静态链接进来——否则加载器会在激活上下文
 * 之前就把 System32 下的旧版载入。 */
static void init_common_controls(void)
{
    wchar_t via[80] = L"";
    HANDLE ctx = create_comctl6_context(via, COUNT_OF(via));
    DWORD ctx_err = (ctx == INVALID_HANDLE_VALUE) ? GetLastError() : 0;
    if (ctx != INVALID_HANDLE_VALUE) {
        ULONG_PTR cookie;
        if (ActivateActCtx(ctx, &cookie)) {
            g_actctx = ctx;
            g_actctx_cookie = cookie;
        } else {
            ctx_err = GetLastError();
            ReleaseActCtx(ctx);
        }
    }

    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES;
    HMODULE comctl = LoadLibraryW(L"comctl32.dll");
    if (comctl) {
        BOOL (WINAPI *init)(const INITCOMMONCONTROLSEX *);
        init = (BOOL (WINAPI *)(const INITCOMMONCONTROLSEX *))(void (*)(void))
               GetProcAddress(comctl, "InitCommonControlsEx");
        if (init) init(&icc);
    }
    if (g_log) {
        wchar_t mod[MAX_PATH] = L"";
        if (comctl) GetModuleFileNameW(comctl, mod, MAX_PATH);
        char *m = w2u(mod), *v = w2u(via);
        trace("init: actctx=%s (%s) error=%lu comctl32=%s",
              g_actctx ? "ok" : "failed", v ? v : "?", ctx_err, m ? m : "?");
        free(m);
        free(v);
    }
}

/* ---------- LinkView：详情对话框里的链接列表 ----------
 * 每行一条路径。按下和松开在同一行 = 用系统默认方式打开；右键 = 打开 / 移除。
 * 链接多时可滚动；悬停时用工具提示显示完整路径。
 */
typedef struct {
    wchar_t **items;
    int n, cap;
    int hover;       /* 悬停行索引，-1 无 */
    int pressed;     /* 鼠标按下的行索引，-1 无 */
    int scroll;      /* 像素 */
    int line_h;
    BOOL tracking;   /* 正在等待 WM_MOUSELEAVE */
    HFONT font;
    HWND tooltip;
} LINKS;

#define LINK_PAD_X 8
#define LINK_COLOR RGB(0, 103, 184)

static int links_hit(HWND h, LINKS *d, int x, int y)
{
    RECT rc;
    GetClientRect(h, &rc);
    if (x < 0 || x > rc.right) return -1;
    int i = (y + d->scroll) / d->line_h;
    return (i >= 0 && i < d->n) ? i : -1;
}

static void links_line_height(HWND h, LINKS *d)
{
    TEXTMETRICW tm;
    memset(&tm, 0, sizeof(tm));
    HDC dc = GetDC(h);
    if (dc) {
        HGDIOBJ old = SelectObject(dc, d->font ? d->font : GetStockObject(DEFAULT_GUI_FONT));
        GetTextMetricsW(dc, &tm);
        SelectObject(dc, old);
        ReleaseDC(h, dc);
    }
    d->line_h = (tm.tmHeight > 0 ? tm.tmHeight : px(16)) + px(8);
}

/* 滚动范围：内容超出可视高度的那部分 */
static int links_max_scroll(HWND h, LINKS *d)
{
    RECT rc;
    GetClientRect(h, &rc);
    int total = d->n * d->line_h;
    return total > rc.bottom ? total - rc.bottom : 0;
}

static void links_scroll(HWND h, LINKS *d, int pos)
{
    if (pos < 0) pos = 0;
    if (pos > links_max_scroll(h, d)) pos = links_max_scroll(h, d);
    if (pos == d->scroll) return;
    d->scroll = pos;
    SCROLLINFO si;
    memset(&si, 0, sizeof(si));
    si.cbSize = sizeof(si);
    si.fMask = SIF_POS;
    si.nPos = pos;
    SetScrollInfo(h, SB_VERT, &si, TRUE);
    InvalidateRect(h, NULL, FALSE);
}

static void links_update_scroll(HWND h, LINKS *d)
{
    RECT rc;
    GetClientRect(h, &rc);
    int total = d->n * d->line_h;
    if (d->scroll > links_max_scroll(h, d)) d->scroll = links_max_scroll(h, d);

    ShowScrollBar(h, SB_VERT, total > rc.bottom);   /* 放得下就不显示滚动条 */

    SCROLLINFO si;
    memset(&si, 0, sizeof(si));
    si.cbSize = sizeof(si);
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0;
    si.nMax = total > 0 ? total - 1 : 0;
    si.nPage = (UINT)rc.bottom;
    si.nPos = d->scroll;
    SetScrollInfo(h, SB_VERT, &si, TRUE);
}

static void links_invalidate_row(HWND h, LINKS *d, int i)
{
    RECT rc;
    GetClientRect(h, &rc);
    int y = i * d->line_h - d->scroll;
    RECT r;
    r.left = 0; r.top = y; r.right = rc.right; r.bottom = y + d->line_h;
    InvalidateRect(h, &r, FALSE);
}

static void links_pop_tooltip(LINKS *d)
{
    if (d->tooltip) SendMessageW(d->tooltip, TTM_POP, 0, 0);
}

static void links_open(HWND h, const wchar_t *path)
{
    HWND owner = GetAncestor(h, GA_ROOTOWNER);   /* 提示框要压在对话框上，而不是它的子窗口 */
    /* 打开前先检查路径还在不在，给出比系统错误更明确的提示 */
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(owner, L"无法打开：这个路径不存在，或者已经被移动、删除。\n\n建议在链接上点右键移除它。",
                    L"路径不存在", MB_OK | MB_ICONWARNING);
        return;
    }
    HINSTANCE r = ShellExecuteW(owner, L"open", path, NULL, NULL, SW_SHOWNORMAL);
    if ((INT_PTR)r <= 32)
        MessageBoxW(owner, L"无法用系统默认程序打开这个路径。", L"打开失败", MB_OK | MB_ICONERROR);
}

static void links_add(HWND h, LINKS *d, const wchar_t *path)
{
    if (d->n >= d->cap) {
        int nc = d->cap ? d->cap * 2 : 8;
        wchar_t **ni = (wchar_t **)realloc(d->items, (size_t)nc * sizeof(wchar_t *));
        if (!ni) return;
        d->items = ni;
        d->cap = nc;
    }
    wchar_t *copy = xwcsdup(path);
    if (!copy) return;
    d->items[d->n++] = copy;
    links_update_scroll(h, d);
    InvalidateRect(h, NULL, FALSE);
}

static void links_clear(LINKS *d)
{
    for (int i = 0; i < d->n; i++) free(d->items[i]);
    d->n = 0;
    d->hover = d->pressed = -1;
    d->scroll = 0;
}

static void links_remove(HWND h, LINKS *d, int i)
{
    if (i < 0 || i >= d->n) return;
    links_pop_tooltip(d);
    free(d->items[i]);
    memmove(&d->items[i], &d->items[i + 1], (size_t)(d->n - i - 1) * sizeof(wchar_t *));
    d->n--;
    d->hover = d->pressed = -1;
    links_update_scroll(h, d);
    InvalidateRect(h, NULL, TRUE);
}

static void links_create_tooltip(HWND h, LINKS *d)
{
    HWND tt = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL,
                              WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
                              CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                              h, NULL, g_hi, NULL);
    if (!tt) return;
    SendMessageW(tt, TTM_SETMAXTIPWIDTH, 0, px(480));   /* 路径很长时自动换行 */
    TOOLINFOW ti;
    memset(&ti, 0, sizeof(ti));
    ti.cbSize = sizeof(ti);
    ti.uFlags = TTF_SUBCLASS;
    ti.hwnd = h;
    ti.uId = 0;
    ti.lpszText = LPSTR_TEXTCALLBACKW;
    GetClientRect(h, &ti.rect);
    SendMessageW(tt, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    d->tooltip = tt;
}

static LRESULT CALLBACK LinkViewProc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    LINKS *d = (LINKS *)GetWindowLongPtrW(h, 0);

    switch (m) {
    case WM_CREATE: {
        d = (LINKS *)calloc(1, sizeof(LINKS));
        if (!d) return -1;
        d->hover = d->pressed = -1;
        SetWindowLongPtrW(h, 0, (LONG_PTR)d);
        links_line_height(h, d);
        links_create_tooltip(h, d);
        return 0;
    }

    case WM_SETFONT:
        d->font = (HFONT)wp;
        links_line_height(h, d);
        links_update_scroll(h, d);
        InvalidateRect(h, NULL, TRUE);
        return 0;

    case WM_GETFONT:
        return (LRESULT)d->font;

    case LM_ADDLINK:
        links_add(h, d, (const wchar_t *)lp);
        return 0;

    case LM_CLEAR:
        links_pop_tooltip(d);
        links_clear(d);
        links_update_scroll(h, d);
        InvalidateRect(h, NULL, TRUE);
        return 0;

    case LM_COUNT:
        return (LRESULT)d->n;

    case LM_GETLINK:
        return ((int)wp >= 0 && (int)wp < d->n) ? (LRESULT)d->items[wp] : 0;

    case WM_SIZE:
        links_update_scroll(h, d);
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc;
        GetClientRect(h, &rc);
        HGDIOBJ old = SelectObject(dc, d->font ? d->font : GetStockObject(DEFAULT_GUI_FONT));
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, LINK_COLOR);
        for (int i = 0; i < d->n; i++) {
            int y = i * d->line_h - d->scroll;
            if (y + d->line_h < rc.top || y > rc.bottom) continue;
            if (i == d->hover || i == d->pressed) {
                RECT rb;
                rb.left = 0; rb.top = y; rb.right = rc.right; rb.bottom = y + d->line_h;
                SetDCBrushColor(dc, (i == d->pressed) ? RGB(205, 232, 255) : RGB(229, 241, 251));
                FillRect(dc, &rb, (HBRUSH)GetStockObject(DC_BRUSH));
            }
            /* DT_PATH_ELLIPSIS：太长时省略中间的目录，保住开头和文件名 */
            RECT rt;
            rt.left = LINK_PAD_X; rt.top = y; rt.right = rc.right - LINK_PAD_X; rt.bottom = y + d->line_h;
            DrawTextW(dc, d->items[i], -1, &rt,
                      DT_SINGLELINE | DT_VCENTER | DT_PATH_ELLIPSIS | DT_NOPREFIX);
        }
        SelectObject(dc, old);
        EndPaint(h, &ps);
        return 0;
    }

    /* 工具提示要显示哪一行的完整路径 */
    case WM_NOTIFY: {
        NMHDR *nh = (NMHDR *)lp;
        if (nh->code == TTN_GETDISPINFOW) {
            NMTTDISPINFOW *di = (NMTTDISPINFOW *)lp;
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(h, &pt);
            int i = links_hit(h, d, pt.x, pt.y);
            di->hinst = NULL;
            di->lpszText = (i >= 0) ? d->items[i] : (wchar_t *)L"";
        }
        return 0;
    }

    case WM_MOUSEMOVE: {
        int i = links_hit(h, d, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (i != d->hover) {
            int old = d->hover;
            d->hover = i;
            if (old >= 0) links_invalidate_row(h, d, old);
            if (i >= 0) links_invalidate_row(h, d, i);
            UpdateWindow(h);
        }
        if (!d->tracking) {
            TRACKMOUSEEVENT t;
            memset(&t, 0, sizeof(t));
            t.cbSize = sizeof(t);
            t.dwFlags = TME_LEAVE;
            t.hwndTrack = h;
            d->tracking = TrackMouseEvent(&t);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        d->tracking = FALSE;
        d->hover = d->pressed = -1;
        InvalidateRect(h, NULL, FALSE);
        return 0;

    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            SetCursor(LoadCursorW(NULL, (d && d->hover >= 0) ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;

    case WM_LBUTTONDOWN:
        d->pressed = links_hit(h, d, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        InvalidateRect(h, NULL, FALSE);
        return 0;

    case WM_LBUTTONUP: {
        int i = links_hit(h, d, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        int pressed = d->pressed;
        d->pressed = -1;
        InvalidateRect(h, NULL, FALSE);
        if (i >= 0 && i == pressed) links_open(h, d->items[i]);
        return 0;
    }

    case WM_RBUTTONUP: {
        int i = links_hit(h, d, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (i < 0) return 0;
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, 1, L"打开");
        AppendMenuW(menu, MF_STRING, 2, L"移除");
        POINT pt;
        GetCursorPos(&pt);
        UINT cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, h, NULL);
        DestroyMenu(menu);
        PostMessageW(h, WM_NULL, 0, 0);
        if (cmd == 1) links_open(h, d->items[i]);
        else if (cmd == 2) links_remove(h, d, i);
        return 0;
    }

    case WM_VSCROLL: {
        int pos = d->scroll;
        RECT rc;
        GetClientRect(h, &rc);
        switch (LOWORD(wp)) {
        case SB_LINEUP:   pos -= d->line_h; break;
        case SB_LINEDOWN: pos += d->line_h; break;
        case SB_PAGEUP:   pos -= rc.bottom; break;
        case SB_PAGEDOWN: pos += rc.bottom; break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: pos = HIWORD(wp); break;
        default: return 0;
        }
        links_scroll(h, d, pos);
        return 0;
    }

    case WM_MOUSEWHEEL: {
        UINT lines = 3;
        if (!SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0)) lines = 3;
        if (lines > 20) lines = 20;
        links_scroll(h, d, d->scroll - MulDiv(d->line_h * (int)lines, GET_WHEEL_DELTA(lp), WHEEL_DELTA));
        return 0;
    }

    case WM_NCDESTROY:
        if (d) {
            links_clear(d);
            free(d->items);
            free(d);
            SetWindowLongPtrW(h, 0, 0);
        }
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

/* ---------- 文件 / 文件夹选择 ---------- */

static wchar_t *pick_path(HWND owner, int folder)
{
    wchar_t *result = NULL;
    IFileDialog *fd = NULL;
    if (FAILED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER,
                                &IID_IFileDialog, (void **)&fd)) || !fd)
        return NULL;

    DWORD opts = 0;
    IFileDialog_GetOptions(fd, &opts);
    opts |= FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST;
    if (folder) opts = (opts | FOS_PICKFOLDERS) & ~(DWORD)FOS_FILEMUSTEXIST;
    else opts |= FOS_FILEMUSTEXIST;
    IFileDialog_SetOptions(fd, opts);
    IFileDialog_SetTitle(fd, folder ? L"选择文件夹" : L"选择文件");

    if (SUCCEEDED(IFileDialog_Show(fd, owner))) {
        IShellItem *si = NULL;
        if (SUCCEEDED(IFileDialog_GetResult(fd, &si)) && si) {
            PWSTR p = NULL;
            if (SUCCEEDED(IShellItem_GetDisplayName(si, SIGDN_FILESYSPATH, &p)) && p) {
                result = xwcsdup(p);
                CoTaskMemFree(p);
            }
            IShellItem_Release(si);
        }
    }
    IFileDialog_Release(fd);
    return result;
}

/* ---------- 添加 / 编辑任务对话框 ---------- */

static INT_PTR CALLBACK AddDlgProc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    (void)lp;
    switch (m) {
    case WM_INITDIALOG:
        SetWindowTextW(h, g_dlg_editing ? L"编辑任务" : L"新的任务");
        SetDlgItemTextW(h, IDOK, g_dlg_editing ? L"保存" : L"添加");
        SendDlgItemMessageW(h, IDC_ADD_EDIT, EM_LIMITTEXT, MAX_TEXT - 1, 0);
        SetDlgItemTextW(h, IDC_ADD_EDIT, g_dlgtext);
        SetFocus(GetDlgItem(h, IDC_ADD_EDIT));
        if (g_dlg_editing) SendDlgItemMessageW(h, IDC_ADD_EDIT, EM_SETSEL, 0, -1);   /* 重新输入即替换 */
        return FALSE;

    case WM_COMMAND:
        if (LOWORD(wp) == IDOK) {
            GetDlgItemTextW(h, IDC_ADD_EDIT, g_dlgtext, MAX_TEXT);
            trace("add dialog OK: length %d", (int)wcslen(g_dlgtext));
            trim_ws(g_dlgtext);
            trace("add dialog OK: length %d after trimming", (int)wcslen(g_dlgtext));
            EndDialog(h, IDOK);
            return TRUE;
        }
        if (LOWORD(wp) == IDCANCEL) {
            g_dlgtext[0] = 0;
            trace("add dialog cancelled");
            EndDialog(h, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

/* 弹出输入框；用户确认且内容非空时返回 TRUE，文本写入 out。 */
static BOOL prompt_text(BOOL editing, const wchar_t *init, wchar_t *out)
{
    if (init) { wcsncpy(g_dlgtext, init, MAX_TEXT - 1); g_dlgtext[MAX_TEXT - 1] = 0; }
    else g_dlgtext[0] = 0;
    g_dlg_editing = editing;

    g_modal++;
    INT_PTR r = DialogBoxParamW(g_hi, MAKEINTRESOURCEW(IDD_ADD), g_main, AddDlgProc, 0);
    g_modal--;
    trace("prompt: result %lld, text length %d", (long long)r, (int)wcslen(g_dlgtext));

    if (r != IDOK || !g_dlgtext[0]) return FALSE;
    wcscpy(out, g_dlgtext);
    return TRUE;
}

/* ---------- 详情对话框 ---------- */

/* 详细描述框里 Ctrl+回车 = 保存（普通回车换行） */
static WNDPROC g_desc_proc;

static LRESULT CALLBACK DescEditProc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    if (m == WM_KEYDOWN && wp == VK_RETURN && (GetKeyState(VK_CONTROL) & 0x8000)) {
        HWND dlg = GetParent(h);
        PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), (LPARAM)GetDlgItem(dlg, IDOK));
        return 0;
    }
    if (m == WM_NCDESTROY) {
        SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)g_desc_proc);
        g_desc_proc = NULL;
    }
    return g_desc_proc ? CallWindowProcW(g_desc_proc, h, m, wp, lp) : DefWindowProcW(h, m, wp, lp);
}

static INT_PTR CALLBACK DetailDlgProc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m) {
    case WM_INITDIALOG: {
        int idx = (int)(INT_PTR)lp;
        if (idx < 0 || idx >= g_store.n) { EndDialog(h, IDCANCEL); return TRUE; }
        SetWindowLongPtrW(h, DWLP_USER, (LONG_PTR)idx);
        Todo *t = &g_store.items[idx];

        wchar_t *w = u2w(t->text);
        SetDlgItemTextW(h, IDC_HDR, w ? w : L"");
        free(w);
        SendDlgItemMessageW(h, IDC_HDR, WM_SETFONT, (WPARAM)g_font_bold, TRUE);

        HWND desc = GetDlgItem(h, IDC_DESC_EDIT);
        if (t->desc) {
            wchar_t *d = u2w(t->desc);
            wchar_t *c = d ? lf_to_crlf(d) : NULL;
            if (c) SetWindowTextW(desc, c);
            free(c);
            free(d);
        }
        if (!g_desc_proc) g_desc_proc = (WNDPROC)GetWindowLongPtrW(desc, GWLP_WNDPROC);
        SetWindowLongPtrW(desc, GWLP_WNDPROC, (LONG_PTR)DescEditProc);

        HWND lv = GetDlgItem(h, IDC_LINKVIEW);
        if (lv) {
            /* 凹陷边框（资源脚本里的 CONTROL 语句放不下扩展样式） */
            SetWindowLongPtrW(lv, GWL_EXSTYLE, GetWindowLongPtrW(lv, GWL_EXSTYLE) | WS_EX_CLIENTEDGE);
            SetWindowPos(lv, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
            for (int i = 0; i < t->nlinks; i++) {
                wchar_t *p = u2w(t->links[i]);
                if (p) {
                    SendMessageW(lv, LM_ADDLINK, 0, (LPARAM)p);
                    free(p);
                }
            }
        }
        SetFocus(desc);
        return FALSE;
    }

    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_BTN_ADDFILE:
        case IDC_BTN_ADDFOLDER: {
            wchar_t *p = pick_path(h, LOWORD(wp) == IDC_BTN_ADDFOLDER);
            if (p) {
                SendMessageW(GetDlgItem(h, IDC_LINKVIEW), LM_ADDLINK, 0, (LPARAM)p);
                free(p);
            }
            return TRUE;
        }

        case IDOK: {
            int idx = (int)(INT_PTR)GetWindowLongPtrW(h, DWLP_USER);
            if (idx < 0 || idx >= g_store.n) { EndDialog(h, IDCANCEL); return TRUE; }
            Todo *t = &g_store.items[idx];

            /* 详细描述 */
            HWND desc = GetDlgItem(h, IDC_DESC_EDIT);
            int len = GetWindowTextLengthW(desc);
            wchar_t *buf = (wchar_t *)malloc(((size_t)len + 1) * sizeof(wchar_t));
            free(t->desc);
            t->desc = NULL;
            if (buf) {
                if (len > 0) GetWindowTextW(desc, buf, len + 1);
                buf[len] = 0;
                crlf_to_lf(buf);
                if (buf[0]) t->desc = w2u(buf);
            }
            free(buf);

            /* 链接以列表控件里的为准 */
            for (int i = 0; i < t->nlinks; i++) free(t->links[i]);
            t->nlinks = 0;
            HWND lv = GetDlgItem(h, IDC_LINKVIEW);
            int count = lv ? (int)SendMessageW(lv, LM_COUNT, 0, 0) : 0;
            for (int i = 0; i < count; i++) {
                const wchar_t *p = (const wchar_t *)SendMessageW(lv, LM_GETLINK, (WPARAM)i, 0);
                char *u = p ? w2u(p) : NULL;
                if (u) {
                    link_add(t, u);
                    free(u);
                }
            }
            EndDialog(h, IDOK);
            return TRUE;
        }

        case IDCANCEL:
            EndDialog(h, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

/* ---------- 数据文件状态（检测程序之外的修改） ---------- */

static void remember_file_state(void)
{
    WIN32_FILE_ATTRIBUTE_DATA fad;
    g_file_known = FALSE;
    if (GetFileAttributesExW(g_data_path_w, GetFileExInfoStandard, &fad) &&
        !(fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        g_file_time = fad.ftLastWriteTime;
        g_file_size = fad.nFileSizeLow;
        g_file_known = TRUE;
    }
}

static BOOL file_changed_externally(void)
{
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!g_file_known) return FALSE;
    if (!GetFileAttributesExW(g_data_path_w, GetFileExInfoStandard, &fad)) return FALSE;
    return CompareFileTime(&fad.ftLastWriteTime, &g_file_time) != 0 ||
           fad.nFileSizeLow != g_file_size;
}

/* ---------- 列表与持久化 ---------- */

static void insert_list_item(int i)
{
    wchar_t *text = u2w(g_store.items[i].text);
    LVITEMW it;
    memset(&it, 0, sizeof(it));
    it.mask = LVIF_TEXT | LVIF_STATE;
    it.iItem = i;
    it.stateMask = LVIS_STATEIMAGEMASK;
    it.state = INDEXTOSTATEIMAGEMASK(g_store.items[i].done ? 2 : 1);
    it.pszText = text ? text : (wchar_t *)L"";
    int at = ListView_InsertItem(g_list, &it);
    free(text);
    if (at < 0) trace("insert of item %d failed", i);
}

static void update_empty_state(void)
{
    BOOL has = g_store.n > 0;
    ShowWindow(g_list, has ? SW_SHOW : SW_HIDE);
    ShowWindow(g_empty, has ? SW_HIDE : SW_SHOW);
}

/* 主窗口不是对话框，没有系统自带的 Tab 导航。列表控件自己的 Tab 处理只在同级控件里
 * 找下一个停靠点，找不到就把焦点留在原地，所以在这里直接把焦点交给「添加」按钮。 */
static WNDPROC g_list_proc;

static LRESULT CALLBACK ListProc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    if (m == WM_KEYDOWN && wp == VK_TAB && g_btn_add) {
        SetFocus(g_btn_add);
        return 0;
    }
    return CallWindowProcW(g_list_proc, h, m, wp, lp);
}

static void select_item(int i)
{
    if (i < 0 || i >= g_store.n) return;
    ListView_SetItemState(g_list, i, LVIS_FOCUSED | LVIS_SELECTED, LVIS_FOCUSED | LVIS_SELECTED);
    ListView_EnsureVisible(g_list, i, FALSE);
}

static void reload_list(void)
{
    g_loading = TRUE;
    SendMessageW(g_list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(g_list);
    for (int i = 0; i < g_store.n; i++) insert_list_item(i);
    SendMessageW(g_list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_list, NULL, TRUE);
    g_loading = FALSE;
    update_empty_state();
}

/* 只在普通（非最大化、非最小化）状态下用屏幕坐标记录窗口位置。
 * GetWindowPlacement 给的是工作区坐标，和 SetWindowPos 混用会让窗口位置逐次上漂。 */
static void capture_normal_rect(void)
{
    if (!g_main || IsZoomed(g_main) || IsIconic(g_main)) return;
    RECT r;
    if (!GetWindowRect(g_main, &r)) return;
    g_pos[0] = r.left;
    g_pos[1] = r.top;
    g_pos[2] = r.right - r.left;
    g_pos[3] = r.bottom - r.top;
    g_pos[5] = (int)g_dpi;
}

static void capture_placement(void)
{
    capture_normal_rect();
    if (g_main) g_pos[4] = IsZoomed(g_main) ? 1 : 0;
}

/* quiet：退出、关机这类来不及等用户处理的场合不弹提示 */
static int do_save(int quiet)
{
    if (!g_data_path[0] || g_readonly) return 0;

    capture_placement();

    /* 文件被别的程序改过而没来得及重新读取：先把那份留下来再覆盖 */
    if (file_changed_externally() && CopyFileW(g_data_path_w, g_backup_path_w, FALSE)) {
        NOTIFYICONDATAW nid;
        memset(&nid, 0, sizeof(nid));
        nid.cbSize = sizeof(nid);
        nid.hWnd = g_main;
        nid.uID = 1;
        nid.uFlags = NIF_INFO;
        nid.dwInfoFlags = NIIF_WARNING | NIIF_RESPECT_QUIET_TIME;
        wcscpy(nid.szInfoTitle, L"数据文件被其他程序修改");
        wcscpy(nid.szInfo, L"已用本程序的内容保存。修改之前的版本备份为 todo.backup.md。");
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }

    int rc = store_save(&g_store, g_data_path, g_pos);
    trace("save: %d items -> %d", g_store.n, rc);
    if (rc == 0) {
        remember_file_state();
        g_save_failed = FALSE;
        return 0;
    }
    if (!g_save_failed && !quiet) {
        wchar_t msg[1400];
        swprintf(msg, COUNT_OF(msg),
                 L"无法写入数据文件，刚才的修改没有保存：\n%ls\n\n"
                 L"请检查文件是否只读，或者正被其他程序占用。", g_data_path_w);
        MessageBoxW(g_main, msg, L"保存失败", MB_OK | MB_ICONERROR);
    }
    g_save_failed = TRUE;
    return -1;
}

static void save_now(void) { do_save(0); }
static void save_quiet(void) { do_save(1); }

/* 数据文件在程序之外被改过（用户手动编辑、同步盘）：以文件为准重新读取。
 * 本程序的每次修改都立即落盘，所以内存里不会有未保存的内容。 */
static void reload_if_changed(void)
{
    if (!g_data_path[0] || g_readonly || g_modal || !file_changed_externally()) return;

    Store fresh;
    int pos[POS_N];
    int rc = store_load(&fresh, g_data_path, pos);
    trace("reload after external change: %d", rc);
    if (rc != 0) return;   /* 读不出来：保持现状 */

    int sel = ListView_GetNextItem(g_list, -1, LVNI_SELECTED);
    store_free(&g_store);
    g_store = fresh;
    reload_list();
    select_item(sel);
    remember_file_state();
}

static void set_done(int i, int done)
{
    if (i < 0 || i >= g_store.n || g_store.items[i].done == done) return;
    g_store.items[i].done = done;
    ListView_SetItemState(g_list, i, INDEXTOSTATEIMAGEMASK(done ? 2 : 1), LVIS_STATEIMAGEMASK);
    InvalidateRect(g_list, NULL, FALSE);
    save_now();
}

/* ---------- 动作 ---------- */

static void on_add(void)
{
    wchar_t buf[MAX_TEXT];
    if (!prompt_text(FALSE, NULL, buf)) return;

    char *u = w2u(buf);
    if (!u) return;
    int idx = todo_add(&g_store, u);
    free(u);
    if (idx < 0) return;

    insert_list_item(idx);
    update_empty_state();
    select_item(idx);
    save_now();
}

static void on_edit(int idx)
{
    if (idx < 0 || idx >= g_store.n) return;
    wchar_t buf[MAX_TEXT];
    wchar_t *init = u2w(g_store.items[idx].text);
    BOOL ok = prompt_text(TRUE, init, buf);
    free(init);
    if (!ok) return;

    char *u = w2u(buf);
    if (!u) return;
    free(g_store.items[idx].text);
    g_store.items[idx].text = u;
    wchar_t *w = u2w(u);
    ListView_SetItemText(g_list, idx, 0, w ? w : (wchar_t *)L"");
    free(w);
    save_now();
}

/* 对话框关闭之后再保存：保存失败的提示框不应该压在还没销毁的对话框上 */
static void open_detail(int idx)
{
    if (idx < 0 || idx >= g_store.n) return;
    g_modal++;
    INT_PTR r = DialogBoxParamW(g_hi, MAKEINTRESOURCEW(IDD_DETAIL), g_main, DetailDlgProc,
                                (LPARAM)(INT_PTR)idx);
    g_modal--;
    if (r == IDOK) save_now();
}

static void ask_delete(int idx)
{
    if (idx < 0 || idx >= g_store.n) return;
    wchar_t *w = u2w(g_store.items[idx].text);
    wchar_t msg[MAX_TEXT + 64];
    swprintf(msg, COUNT_OF(msg), L"确定删除“%ls”吗？\n\n它的详细描述和资料链接会一起删除。", w ? w : L"");
    free(w);

    g_modal++;
    INT_PTR r = MessageBoxW(g_main, msg, L"删除待办", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2);
    g_modal--;
    if (r != IDYES) return;

    todo_remove(&g_store, idx);
    reload_list();
    select_item(idx < g_store.n ? idx : g_store.n - 1);
    save_now();
}

static void run_action(int action, int i)
{
    switch (action) {
    case ACT_DETAIL: open_detail(i); break;
    case ACT_EDIT:   on_edit(i); break;
    case ACT_TOGGLE: if (i >= 0 && i < g_store.n) set_done(i, !g_store.items[i].done); break;
    case ACT_DELETE: ask_delete(i); break;
    case ACT_ADD:    on_add(); break;
    case ACT_RELOAD: reload_if_changed(); break;
    case ACT_WARN_READONLY: {
        wchar_t msg[1400];
        swprintf(msg, COUNT_OF(msg),
                 L"数据文件存在但读取失败。为了不覆盖里面的内容，本次运行不会保存任何修改：\n\n%ls",
                 g_data_path_w);
        MessageBoxW(g_main, msg, L"无法读取数据文件", MB_OK | MB_ICONERROR);
        break;
    }
    }
}

/* 右键菜单的命令在菜单关闭后同步执行；列表通知里的命令用 WM_APP_ACTION 延后，
 * 避免在列表控件处理鼠标 / 按键消息的过程中再套一层模态对话框。 */
static void show_list_menu(int item)
{
    if (item < 0 || item >= g_store.n) return;
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, ACT_DETAIL, L"详情…");
    AppendMenuW(menu, MF_STRING, ACT_EDIT, L"编辑任务");
    AppendMenuW(menu, MF_STRING, ACT_TOGGLE,
                g_store.items[item].done ? L"标记为未完成" : L"标记为已完成");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, ACT_DELETE, L"删除");
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(g_main);
    UINT cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, g_main, NULL);
    PostMessageW(g_main, WM_NULL, 0, 0);
    DestroyMenu(menu);
    run_action((int)cmd, item);
}

/* ---------- 托盘 ---------- */

static void tray_add(void)
{
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_main;
    nid.uID = 1;
    nid.uFlags = NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_APP_TRAY;
    wcsncpy(nid.szTip, APP_TITLE, COUNT_OF(nid.szTip) - 1);
    if (!g_tray_icon) g_tray_icon = load_app_icon(GetSystemMetrics(SM_CXSMICON));
    if (g_tray_icon) {
        nid.uFlags |= NIF_ICON;
        nid.hIcon = g_tray_icon;
    }
    Shell_NotifyIconW(NIM_ADD, &nid);
}

static void tray_remove(void)
{
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_main;
    nid.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &nid);
}

static void tray_notify(const wchar_t *title, const wchar_t *text)
{
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_main;
    nid.uID = 1;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = NIIF_NONE | NIIF_RESPECT_QUIET_TIME;
    wcsncpy(nid.szInfoTitle, title, COUNT_OF(nid.szInfoTitle) - 1);
    wcsncpy(nid.szInfo, text, COUNT_OF(nid.szInfo) - 1);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

static void show_main(HWND hwnd)
{
    if (!IsWindowVisible(hwnd)) ShowWindow(hwnd, SW_SHOW);
    else if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    SetForegroundWindow(hwnd);
}

static void hide_to_tray(HWND hwnd)
{
    save_quiet();
    ShowWindow(hwnd, SW_HIDE);

    /* 收起到托盘后把工作集交还给系统：长期后台驻留时占用更小，用到时再换回来 */
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);

    if (!g_hidden_once) {
        g_hidden_once = TRUE;
        tray_notify(L"待办清单已收起到托盘",
                    L"程序仍在后台运行。双击托盘图标可以重新打开，右键托盘图标可以退出。");
    }
}

static void on_tray(HWND hwnd, LPARAM lp)
{
    if (lp == WM_LBUTTONUP || lp == WM_LBUTTONDBLCLK) {
        show_main(hwnd);
    } else if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU) {
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, 1, L"打开待办清单");
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
        AppendMenuW(menu, MF_STRING, 2, L"退出");
        POINT pt;
        GetCursorPos(&pt);
        SetForegroundWindow(hwnd);   /* 否则点菜单外面时菜单不会自动关闭 */
        UINT cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, hwnd, NULL);
        DestroyMenu(menu);
        PostMessageW(hwnd, WM_NULL, 0, 0);
        if (cmd == 1) show_main(hwnd);
        else if (cmd == 2 && !g_modal) DestroyWindow(hwnd);
    }
}

/* ---------- 布局 ---------- */

static void layout_main(HWND hwnd)
{
    if (!g_list) return;
    RECT rc;
    GetClientRect(hwnd, &rc);
    int w = rc.right, bar_h = px(BAR_H);
    int list_h = rc.bottom > bar_h ? rc.bottom - bar_h : rc.bottom;

    MoveWindow(g_list, 0, 0, w, list_h, TRUE);
    MoveWindow(g_empty, 0, 0, w, list_h, TRUE);

    int margin = px(10), btn_w = px(96), btn_h = px(28);
    MoveWindow(g_btn_add, margin, rc.bottom - bar_h + (bar_h - btn_h) / 2, btn_w, btn_h, TRUE);

    int hint_x = margin + btn_w + margin;
    int hint_w = w > hint_x + margin ? w - hint_x - margin : 0;
    MoveWindow(g_hint, hint_x, rc.bottom - bar_h + (bar_h - px(HINT_H)) / 2, hint_w, px(HINT_H), TRUE);

    /* 唯一的一列铺满整行，留出滚动条的宽度 */
    int col = w - metric(SM_CXVSCROLL) - px(4);
    ListView_SetColumnWidth(g_list, 0, col > 10 ? col : 10);

    RECT bar;
    bar.left = 0; bar.top = rc.bottom - bar_h; bar.right = rc.right; bar.bottom = rc.bottom;
    InvalidateRect(hwnd, &bar, TRUE);
}

/* 启动时确定窗口大小：有保存的位置就按它来（显示器缩放变了则换算），否则用默认大小。
 * 同时保证窗口不超过工作区、标题栏有一段留在屏幕内。 */
static void fit_initial_size(HWND hwnd)
{
    MONITORINFO mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) return;

    int w, h;
    if (g_placed) {
        w = g_pos[2];
        h = g_pos[3];
        if (g_pos[5] > 0 && g_pos[5] != (int)g_dpi) {
            w = MulDiv(w, (int)g_dpi, g_pos[5]);
            h = MulDiv(h, (int)g_dpi, g_pos[5]);
        }
    } else {
        w = px(DEF_WIN_W);
        h = px(DEF_WIN_H);
    }
    int max_w = mi.rcWork.right - mi.rcWork.left, max_h = mi.rcWork.bottom - mi.rcWork.top;
    if (w > max_w) w = max_w;
    if (h > max_h) h = max_h;

    RECT r;
    if (!GetWindowRect(hwnd, &r)) return;
    int x = r.left, y = r.top, keep = px(80);
    if (x + keep > mi.rcWork.right) x = mi.rcWork.right - keep;
    if (y + keep > mi.rcWork.bottom) y = mi.rcWork.bottom - keep;
    if (x < mi.rcWork.left) x = mi.rcWork.left;
    if (y < mi.rcWork.top) y = mi.rcWork.top;

    if (x != r.left || y != r.top || (r.right - r.left) != w || (r.bottom - r.top) != h)
        SetWindowPos(hwnd, NULL, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

/* 返回 FALSE 表示界面创建失败（此时窗口已销毁） */
static BOOL on_create(HWND hwnd)
{
    g_main = hwnd;
    g_dpi = dpi_for_window(hwnd);

    g_bar_brush = CreateSolidBrush(RGB(245, 245, 245));
    g_line_brush = CreateSolidBrush(RGB(225, 225, 225));
    make_fonts();

    g_list = CreateWindowExW(0, WC_LISTVIEWW, NULL,
                             WS_CHILD | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL |
                             LVS_SHOWSELALWAYS | LVS_NOCOLUMNHEADER,
                             0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_LIST, g_hi, NULL);
    g_btn_add = CreateWindowExW(0, L"BUTTON", L"＋ 添加",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_ADD, g_hi, NULL);
    g_empty = CreateWindowExW(0, L"STATIC", L"暂无待办，点击下方“＋ 添加”新建",
                              WS_CHILD | SS_CENTER | SS_CENTERIMAGE,
                              0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_EMPTY, g_hi, NULL);
    g_hint = CreateWindowExW(0, L"STATIC", L"双击任务添加详情 · 关闭后驻留托盘",
                             WS_CHILD | WS_VISIBLE | SS_RIGHT | SS_ENDELLIPSIS,
                             0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_HINT, g_hi, NULL);
    if (!g_list || !g_btn_add || !g_empty || !g_hint) {
        MessageBoxW(NULL, L"界面创建失败（公共控件不可用），程序即将退出。", APP_TITLE, MB_OK | MB_ICONERROR);
        return FALSE;
    }

    /* 复选框样式必须在插入条目之前设置：设置它会清掉已有的勾选状态 */
    ListView_SetExtendedListViewStyleEx(g_list,
        LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER,
        LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    LVCOLUMNW lc;
    memset(&lc, 0, sizeof(lc));
    lc.mask = LVCF_WIDTH;
    lc.cx = 10;
    ListView_InsertColumn(g_list, 0, &lc);

    apply_fonts();
    g_list_proc = (WNDPROC)SetWindowLongPtrW(g_list, GWLP_WNDPROC, (LONG_PTR)ListProc);
    g_msg_taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    tray_add();
    reload_list();
    layout_main(hwnd);
    update_icons(hwnd);
    return TRUE;
}

static void on_dpichanged(HWND hwnd, WPARAM wp, LPARAM lp)
{
    UINT dpi = HIWORD(wp);
    if (dpi && dpi != g_dpi) {
        g_dpi = dpi;
        make_fonts();
        apply_fonts();
        update_icons(hwnd);
    }
    /* 按系统给的建议矩形调整：拖到另一台显示器时鼠标仍停在窗口的相对位置上 */
    const RECT *r = (const RECT *)lp;
    SetWindowPos(hwnd, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    layout_main(hwnd);
}

/* ---------- 列表通知 ---------- */

static LRESULT on_notify(LPARAM lp)
{
    NMHDR *nm = (NMHDR *)lp;
    if (nm->idFrom != IDC_LIST) return 0;

    switch (nm->code) {
    case NM_DBLCLK: {
        /* iItem 只有在点到图标或第一列文字上时才有效；点到行的其他位置要自己命中测试 */
        NMITEMACTIVATE *ia = (NMITEMACTIVATE *)lp;
        int item = ia->iItem;
        UINT flags = 0;
        LVHITTESTINFO ht;
        memset(&ht, 0, sizeof(ht));
        ht.pt = ia->ptAction;
        if (ListView_SubItemHitTest(g_list, &ht) >= 0) {
            if (item < 0) item = ht.iItem;
            flags = ht.flags;
        }
        /* 双击复选框是在勾选，不是在打开详情 */
        if (item >= 0 && !(flags & LVHT_ONITEMSTATEICON))
            PostMessageW(g_main, WM_APP_ACTION, ACT_DETAIL, (LPARAM)(INT_PTR)item);
        return 0;
    }

    case NM_RETURN: {
        int sel = ListView_GetNextItem(g_list, -1, LVNI_SELECTED);
        if (sel >= 0) PostMessageW(g_main, WM_APP_ACTION, ACT_DETAIL, (LPARAM)(INT_PTR)sel);
        return 0;
    }

    case NM_RCLICK: {
        NMITEMACTIVATE *ia = (NMITEMACTIVATE *)lp;
        int item = ia->iItem;
        if (item < 0) item = ListView_GetNextItem(g_list, -1, LVNI_SELECTED);
        if (item >= 0) {
            select_item(item);
            show_list_menu(item);
        }
        return 0;
    }

    case LVN_KEYDOWN: {
        NMLVKEYDOWN *kd = (NMLVKEYDOWN *)lp;
        int sel = ListView_GetNextItem(g_list, -1, LVNI_SELECTED);
        if (kd->wVKey == VK_DELETE && sel >= 0)
            PostMessageW(g_main, WM_APP_ACTION, ACT_DELETE, (LPARAM)(INT_PTR)sel);
        else if (kd->wVKey == VK_F2 && sel >= 0)
            PostMessageW(g_main, WM_APP_ACTION, ACT_EDIT, (LPARAM)(INT_PTR)sel);
        else if (kd->wVKey == VK_INSERT)
            PostMessageW(g_main, WM_APP_ACTION, ACT_ADD, 0);
        return 0;   /* Tab 在 ListProc 里处理 */
    }

    case LVN_ITEMCHANGED: {
        /* uChanged 用的是 LVIF_* 标志（取值同 LVITEM.mask），不是 LVIS_* 状态位 */
        const NMLISTVIEW *p = (const NMLISTVIEW *)lp;
        if (g_loading || !(p->uChanged & LVIF_STATE)) return 0;
        int i = p->iItem;
        if (i < 0 || i >= g_store.n) return 0;
        int image = (p->uNewState & LVIS_STATEIMAGEMASK) >> 12;
        if (image != 1 && image != 2) return 0;
        if (g_store.items[i].done == (image == 2)) return 0;
        g_store.items[i].done = (image == 2);
        InvalidateRect(g_list, NULL, FALSE);   /* 删除线 / 灰字随勾选状态变化 */
        save_now();
        return 0;
    }

    case NM_CUSTOMDRAW: {
        NMLVCUSTOMDRAW *cd = (NMLVCUSTOMDRAW *)lp;
        if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
        if (cd->nmcd.dwDrawStage != CDDS_ITEMPREPAINT) return CDRF_DODEFAULT;

        int i = (int)cd->nmcd.dwItemSpec;
        if (i < 0 || i >= g_store.n || !g_store.items[i].done) return CDRF_DODEFAULT;
        /* 已完成：删除线；未选中时再置灰（选中行用系统的高亮颜色，保证对比度） */
        SelectObject(cd->nmcd.hdc, g_font_strike);
        if (!(cd->nmcd.uItemState & CDIS_SELECTED)) cd->clrText = RGB(128, 128, 128);
        return CDRF_NEWFONT;
    }
    }
    return 0;
}

/* ---------- 主窗口过程 ---------- */

static LRESULT CALLBACK WndProc(HWND hwnd, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m) {
    case WM_CREATE:
        return on_create(hwnd) ? 0 : -1;

    case WM_ACTIVATE:
        /* 回到前台：数据文件可能刚被其他程序（编辑器、同步盘）改过 */
        if (LOWORD(wp) != WA_INACTIVE) PostMessageW(hwnd, WM_APP_ACTION, ACT_RELOAD, 0);
        break;

    case WM_NCCREATE:
        enable_nonclient_scaling(hwnd);
        break;

    case WM_SIZE:
        if (wp != SIZE_MINIMIZED) layout_main(hwnd);
        return 0;

    case WM_GETMINMAXINFO: {
        MINMAXINFO *mmi = (MINMAXINFO *)lp;
        mmi->ptMinTrackSize.x = px(MIN_WIN_W);
        mmi->ptMinTrackSize.y = px(MIN_WIN_H);
        return 0;
    }

    case WM_EXITSIZEMOVE:
        save_quiet();   /* 移动 / 缩放之后立刻记下窗口位置，异常退出也不丢 */
        return 0;

    case WM_SETFOCUS:
        /* 窗口本身拿到焦点时交给列表：空格勾选、回车详情、上下键立即可用 */
        if (g_list && IsWindowVisible(g_list)) SetFocus(g_list);
        else if (g_btn_add) SetFocus(g_btn_add);
        return 0;

    case WM_CLOSE:
        hide_to_tray(hwnd);   /* 关闭 = 收起到托盘，继续后台运行 */
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        int top = rc.bottom - px(BAR_H);
        RECT bar;
        bar.left = 0; bar.top = top; bar.right = rc.right; bar.bottom = rc.bottom;
        RECT line;
        line.left = 0; line.top = top; line.right = rc.right; line.bottom = top + 1;
        if (g_bar_brush) FillRect(dc, &bar, g_bar_brush);
        if (g_line_brush) FillRect(dc, &line, g_line_brush);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_CTLCOLORSTATIC: {
        HWND ctl = (HWND)lp;
        HDC dc = (HDC)wp;
        SetBkMode(dc, TRANSPARENT);
        if (ctl == g_hint) {
            SetTextColor(dc, RGB(128, 128, 128));
            return (LRESULT)g_bar_brush;
        }
        if (ctl == g_empty) {
            SetTextColor(dc, RGB(128, 128, 128));
            return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
        }
        return FALSE;
    }

    case WM_ENDSESSION:
        if (wp) save_quiet();
        return 0;

    case WM_DPICHANGED:
        on_dpichanged(hwnd, wp, lp);
        return 0;

    case WM_COMMAND:
        if (LOWORD(wp) == IDC_BTN_ADD) {
            run_action(ACT_ADD, -1);
            return 0;
        }
        break;

    case WM_NOTIFY:
        return on_notify(lp);

    case WM_APP_TRAY:
        on_tray(hwnd, lp);
        return 0;

    case WM_APP_SHOW:
        show_main(hwnd);
        return 0;

    case WM_APP_EXIT:
        if (!g_modal) DestroyWindow(hwnd);
        return 0;

    case WM_APP_ACTION:
        run_action((int)wp, (int)(INT_PTR)lp);
        return 0;

    case WM_DESTROY:
        tray_remove();
        save_quiet();
        store_free(&g_store);
        if (g_font) DeleteObject(g_font);
        if (g_font_strike) DeleteObject(g_font_strike);
        if (g_font_bold) DeleteObject(g_font_bold);
        if (g_bar_brush) DeleteObject(g_bar_brush);
        if (g_line_brush) DeleteObject(g_line_brush);
        if (g_tray_icon) DestroyIcon(g_tray_icon);
        if (g_actctx) {
            DeactivateActCtx(0, g_actctx_cookie);
            ReleaseActCtx(g_actctx);
        }
        PostQuitMessage(0);
        return 0;
    }

    /* Explorer 重启（或登录时外壳在本程序之后才启动）：托盘图标会全部消失，无条件重建。
     * 只在窗口隐藏时才重建的话，之后关闭窗口就没有入口了。 */
    if (m == g_msg_taskbar_created) {
        tray_add();
        return 0;
    }
    return DefWindowProcW(hwnd, m, wp, lp);
}

/* ---------- 数据文件路径与加载 ---------- */

/* 数据目录：默认 %APPDATA%\SimpleTodo。环境变量 SIMPLETODO_DATA_DIR 指向一个目录时改用它
 * （例如放进同步盘里的文件夹）；上级目录需要已经存在。 */
#define DATA_DIR_ENV L"SIMPLETODO_DATA_DIR"

static void build_data_paths(void)
{
    wchar_t dir[1024];
    DWORD n = GetEnvironmentVariableW(DATA_DIR_ENV, dir, COUNT_OF(dir));
    if (n == 0 || n >= COUNT_OF(dir)) {
        PWSTR app = NULL;
        dir[0] = 0;
        if (SUCCEEDED(SHGetKnownFolderPath(&FOLDERID_RoamingAppData, 0, NULL, &app)) && app) {
            swprintf(dir, COUNT_OF(dir), L"%ls\\%ls", app, DATA_DIR);
            CoTaskMemFree(app);
        }
    }
    if (!dir[0]) return;

    CreateDirectoryW(dir, NULL);   /* 已存在时失败，忽略 */
    swprintf(g_data_path_w, COUNT_OF(g_data_path_w), L"%ls\\%ls", dir, DATA_FILE);
    swprintf(g_backup_path_w, COUNT_OF(g_backup_path_w), L"%ls\\%ls", dir, BACKUP_FILE);

    wchar_t legacy[1024];
    swprintf(legacy, COUNT_OF(legacy), L"%ls\\%ls", dir, LEGACY_FILE);
    char *u = w2u(legacy);
    if (u) {
        strncpy(g_legacy_path, u, sizeof(g_legacy_path) - 1);
        g_legacy_path[sizeof(g_legacy_path) - 1] = 0;
        free(u);
    }
    u = w2u(g_data_path_w);
    if (u) {
        strncpy(g_data_path, u, sizeof(g_data_path) - 1);
        g_data_path[sizeof(g_data_path) - 1] = 0;
        free(u);
    }
}

static void load_store(void)
{
    int r = store_load(&g_store, g_data_path, g_pos);

    /* todo.md 还不存在但有 v1.0.0 的 todos.txt：读出来并立即写成 Markdown（旧文件保留） */
    if (r == -1 && g_legacy_path[0] && store_load(&g_store, g_legacy_path, g_pos) == 0)
        r = store_save(&g_store, g_data_path, g_pos) == 0 ? 0 : -1;

    /* 文件在却读不出来：进入只读模式，避免拿空列表把它覆盖掉 */
    g_readonly = (r == -2);
    g_placed = (g_pos[2] > 0 && g_pos[3] > 0);
    remember_file_state();
}

/* ---------- 入口 ---------- */

static BOOL has_arg(PWSTR cmd, const wchar_t *name)
{
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(cmd, &argc);
    BOOL found = FALSE;
    for (int i = 1; argv && i < argc; i++)
        if (_wcsicmp(argv[i], name) == 0) { found = TRUE; break; }
    if (argv) LocalFree(argv);
    return found;
}

int APIENTRY wWinMain(HINSTANCE hi, HINSTANCE prev, PWSTR cmd, int show)
{
    (void)prev;
    (void)show;
    g_hi = hi;
    trace_open();
    g_sys_dpi = system_dpi();
    g_dpi = g_sys_dpi;
    load_system_font();
    if (g_log) {
        char *face = w2u(g_font_face);
        trace("start: system dpi %u, font %dpt %s", g_sys_dpi, g_font_pt, face ? face : "?");
        free(face);
    }

    /* 单实例：再次启动时只是通知已有的实例 */
    HANDLE mutex = CreateMutexW(NULL, TRUE, MUTEX_NAME);
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        /* 首个实例可能刚启动、窗口还没建出来：稍等一下再通知，别让这次双击石沉大海 */
        HWND ex = NULL;
        for (int i = 0; i < 20 && !(ex = FindWindowW(APP_CLASS, NULL)); i++) Sleep(50);
        if (ex) {
            if (has_arg(cmd, L"--exit")) PostMessageW(ex, WM_APP_EXIT, 0, 0);
            else if (!has_arg(cmd, L"--hidden")) PostMessageW(ex, WM_APP_SHOW, 0, 0);
        }
        CloseHandle(mutex);
        return 0;
    }

    if (FAILED(OleInitialize(NULL))) return 1;
    init_common_controls();

    WNDCLASSW wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hi;
    wc.lpszClassName = APP_CLASS;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hIcon = LoadIconW(hi, MAKEINTRESOURCEW(IDI_APP));
    if (!wc.hIcon) wc.hIcon = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassW(&wc);

    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = LinkViewProc;
    wc.hInstance = hi;
    wc.lpszClassName = LINKVIEW_CLASS;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    wc.style = CS_DBLCLKS;   /* 连点的第二次是 WM_LBUTTONDBLCLK，不要当成两次单击各打开一遍 */
    wc.cbWndExtra = sizeof(LONG_PTR);
    RegisterClassW(&wc);

    build_data_paths();
    load_store();
    if (g_log) {
        char *path = w2u(g_data_path_w);
        trace("data file: %s (%d items, readonly %d)", path ? path : "(none)", g_store.n, g_readonly);
        free(path);
    }

    int x = CW_USEDEFAULT, y = CW_USEDEFAULT, w = px(DEF_WIN_W), h = px(DEF_WIN_H);
    if (g_placed) {
        RECT rr;
        rr.left = g_pos[0]; rr.top = g_pos[1];
        rr.right = g_pos[0] + g_pos[2]; rr.bottom = g_pos[1] + g_pos[3];
        if (MonitorFromRect(&rr, MONITOR_DEFAULTTONULL)) {   /* 那块显示器还在 */
            x = g_pos[0];
            y = g_pos[1];
            w = g_pos[2];
            h = g_pos[3];
        } else {
            g_placed = FALSE;
        }
    }

    /* WS_CLIPCHILDREN：窗口重画时不擦除列表占的区域，拖动缩放不闪 */
    HWND wnd = CreateWindowExW(0, APP_CLASS, APP_TITLE, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                               x, y, w, h, NULL, NULL, hi, NULL);
    if (!wnd) {
        OleUninitialize();
        if (mutex) CloseHandle(mutex);
        return 1;
    }

    /* 窗口尺寸要等 CreateWindowEx 返回后再定：用 CW_USEDEFAULT 创建的窗口在 WM_CREATE
     * 阶段坐标可能还没算出来 */
    fit_initial_size(wnd);
    layout_main(wnd);

    ShowWindow(wnd, has_arg(cmd, L"--hidden") ? SW_HIDE
                   : (g_pos[4] ? SW_SHOWMAXIMIZED : SW_SHOW));
    UpdateWindow(wnd);
    if (g_readonly) PostMessageW(wnd, WM_APP_ACTION, ACT_WARN_READONLY, 0);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        /* 焦点在「添加」按钮上按 Tab 回到列表（列表 → 按钮见 ListProc） */
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_TAB && msg.hwnd == g_btn_add) {
            SetFocus(g_list);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    OleUninitialize();
    if (mutex) CloseHandle(mutex);
    return (int)msg.wParam;
}
